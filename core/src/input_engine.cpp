//
//  input_engine.cpp — 对应 Fire/FireInputController.swift + Fire/Fire.swift
//  17 段 handler 链 + 35/52/53 顶字状态机 + 二三组词/造词状态机。
//
#include "fire/input_engine.h"

#include <algorithm>
#include <cctype>
#include <functional>

#include "fire/perf_log.h"

namespace fire {

namespace {
bool str_is_all_alpha(const std::string& s) {
    if (s.empty()) return false;
    for (char c : s) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) return false;
    }
    return true;
}

bool parse_int(const std::string& s, int& out) {
    if (s.empty()) return false;
    size_t i = 0;
    bool neg = false;
    if (s[0] == '-') { neg = true; i = 1; }
    if (i >= s.size()) return false;
    long v = 0;
    for (; i < s.size(); ++i) {
        if (s[i] < '0' || s[i] > '9') return false;
        v = v * 10 + (s[i] - '0');
    }
    out = static_cast<int>(neg ? -v : v);
    return true;
}

std::string to_upper(const std::string& s) {
    std::string r = s;
    for (char& c : r) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return r;
}
}  // namespace

InputEngine::InputEngine(Config& config, IDictService& dict, InputClient& client)
    : config_(config), dict_(dict), client_(client), punctuation_(config) {}

// ---- 对应 Fire.getCandidates ----
QueryResult InputEngine::get_candidates(const std::string& origin, int page) {
    QueryResult empty;
    if (origin.empty()) return empty;
    // ` + 拼音反查形码
    if (config_.z_key_query && !origin.empty() && origin[0] == '`') {
        std::string pinyin = origin.substr(1);
        return dict_.GetReverseLookup(pinyin, page);
    }
    return dict_.GetCandidates(origin, page);
}

// ---- 中英文切换，对应 Fire.toggleInputMode ----
void InputEngine::toggle_input_mode() {
    input_mode_ = (input_mode_ == InputMode::EnUS) ? InputMode::ZhHans : InputMode::EnUS;
    client_.show_input_mode_toast(input_mode_ == InputMode::EnUS ? "英" : "中");
}

void InputEngine::set_input_mode(InputMode mode, bool show_tip) {
    if (mode == input_mode_) return;
    input_mode_ = mode;
    if (show_tip) {
        client_.show_input_mode_toast(input_mode_ == InputMode::EnUS ? "英" : "中");
    }
}

// ---- 按应用输入模式（per-app），对应 FireInputServer.swift ----
bool InputEngine::restore_input_mode_for_app(const std::string& app_id) {
    if (app_id.empty()) return false;
    InputMode before = input_mode_;
    // 1) 优先应用固定设置
    auto it = config_.app_settings.find(app_id);
    if (it != config_.app_settings.end()) {
        if (it->second == InputModeSetting::ZhHans) {
            set_input_mode(InputMode::ZhHans, false);
            return before != input_mode_;
        }
        if (it->second == InputModeSetting::EnUS) {
            set_input_mode(InputMode::EnUS, false);
            return before != input_mode_;
        }
        // RecentUsed 落到缓存逻辑
    }
    // 2) 启用「保持应用最后使用的输入模式」时读缓存
    if (config_.keep_app_input_mode) {
        if (auto cached = input_mode_cache_.get(app_id)) {
            set_input_mode(*cached, false);
            return before != input_mode_;
        }
    }
    return false;
}

void InputEngine::save_input_mode_for_app(const std::string& app_id) {
    if (app_id.empty()) return;
    if (!config_.keep_app_input_mode) return;
    // 有固定设置的应用不写缓存（与 macOS 版一致）
    if (config_.app_settings.find(app_id) != config_.app_settings.end()) return;
    input_mode_cache_.put(app_id, input_mode_);
}

// ---- _originalString didSet 等价 ----
void InputEngine::set_original_string(const std::string& value) {
    original_string_ = value;
    group23_escape_hold_ = false;  // 编码变动后重新允许自动进入造词
    if (cur_page_ != 1) {
        cur_page_ = 1;
        mark_text();
        return;
    }
    mark_text();
    if (utf8_length(original_string_) > 0) {
        refresh_candidates_window();
    } else {
        client_.hide_candidates();
    }
}

void InputEngine::mark_text() {
    // 对应 markText。组字区展示串：
    std::string selected;
    bool show_code = config_.show_code_in_window &&
                     (config_.candidates_direction != CandidatesDirection::None ||
                      is_reverse_lookup_mode());
    if (show_code) {
        selected = utf8_length(original_string_) > 0 ? " " : "";
    } else {
        selected = display_original_string();
    }
    if (selected.empty()) {
        client_.clear_marked_text();
    } else {
        client_.set_marked_text(selected);
    }
}

WubiDingMode InputEngine::current_wubi_ding_mode() const {
    WubiDingMode mode = config_.wubi_ding_mode;
    if (mode == WubiDingMode::None && config_.wubi35_ding) {
        return WubiDingMode::Ding35;
    }
    return mode;
}

bool InputEngine::is_reverse_lookup_mode() const {
    return config_.z_key_query && input_mode_ == InputMode::ZhHans &&
           !original_string_.empty() && original_string_[0] == '`';
}

// 对应 getWubi35DingDisplayOriginalString
std::string InputEngine::display_original_string() const {
    // 造词中：已选字 + 剩余编码（如「万oau」）
    if (group23_creating_) {
        std::string s;
        for (const auto& p : group23_picked_) s += p.second;
        s += group23_remaining_code();
        return s;
    }
    if (!(input_mode_ == InputMode::ZhHans && current_wubi_ding_mode() == WubiDingMode::Ding35 &&
          config_.code_mode == CodeMode::Wubi && wubi35_has_space_after_third_)) {
        return original_string_;
    }
    size_t len = utf8_length(original_string_);
    if (len < 3) return original_string_;
    if (len == 3) return original_string_ + "_";
    return utf8_prefix(original_string_, 3) + "_" + utf8_suffix(original_string_, len - 3);
}

void InputEngine::remember_dynamic_frequency_if_needed(const Candidate& candidate) {
    if (is_reverse_lookup_mode() || candidate.text.empty()) return;
    dict_.RememberDynamicFrequency(original_string_, candidate);
}

std::optional<Candidate> InputEngine::first_valid_candidate(const std::string& code) {
    QueryResult r = get_candidates(code, 1);
    for (const auto& c : r.candidates) {
        if (c.type != CandidateType::Placeholder) return c;
    }
    return std::nullopt;
}

std::pair<std::optional<Candidate>, std::optional<Candidate>> InputEngine::wubi52_pair(
    const std::string& code) {
    if (utf8_length(code) != 4) return {std::nullopt, std::nullopt};
    std::string left_code = utf8_prefix(code, 2);
    std::string right_code = utf8_suffix(code, 2);
    return {first_valid_candidate(left_code), first_valid_candidate(right_code)};
}

std::optional<Candidate> InputEngine::wubi52_combo(const std::string& code) {
    auto pair = wubi52_pair(code);
    if (!pair.first || !pair.second) return std::nullopt;
    return Candidate(code, pair.first->text + pair.second->text, CandidateType::Wb);
}

bool InputEngine::commit_wubi52_leading_pair_and_carry(const std::string& next_input) {
    if (utf8_length(original_string_) != 4) return false;
    std::string left_code = utf8_prefix(original_string_, 2);
    std::string carry = utf8_suffix(original_string_, 2) + next_input;
    auto left = first_valid_candidate(left_code);
    if (!left) return false;
    insert_candidate(*left);
    set_original_string(carry);
    return true;
}

// ======================= 二三组词 =======================

// 激活条件：开关打开 + 纯五笔 + 顶字关闭 + 中文 + 非反查/临时英文。
bool InputEngine::group23_active() const {
    return config_.enable_23_group_words && config_.code_mode == CodeMode::Wubi &&
           current_wubi_ding_mode() == WubiDingMode::None && input_mode_ == InputMode::ZhHans &&
           !is_reverse_lookup_mode() &&
           (original_string_.empty() || original_string_[0] != config_.temp_en_trigger);
}

// 造词中尚未消费的编码 = 全部编码 - 已选字占用
std::string InputEngine::group23_remaining_code() const {
    size_t used = 0;
    for (const auto& p : group23_picked_) used += p.first.size();
    if (used >= original_string_.size()) return "";
    return original_string_.substr(used);
}

// 造词候选：剩余编码前 2/3 码的精确单字，空时补 Placeholder 提示。
// 剩余恰为 3 码时优先展示 3 码字：此时选 2 码字会剩 1 个无法分段的死码，
// 而 3 码字能一次收尾完成造词（2 码字仍保留，仅排后）。
std::vector<Candidate> InputEngine::group23_segment_candidates() {
    const double perf_t0 = perf_now_ms();
    std::vector<Candidate> out;
    std::string remaining = group23_remaining_code();
    if (remaining.size() >= 2) {
        QueryResult c2 = dict_.GetExactCodeChars(remaining.substr(0, 2), 1);
        QueryResult c3;
        if (remaining.size() >= 3) {
            c3 = dict_.GetExactCodeChars(remaining.substr(0, 3), 1);
        }
        bool prefer3 = remaining.size() == 3;
        const std::vector<Candidate>& first = prefer3 ? c3.candidates : c2.candidates;
        const std::vector<Candidate>& second = prefer3 ? c2.candidates : c3.candidates;
        for (const auto& c : first) out.push_back(c);
        for (const auto& c : second) out.push_back(c);
    }
    if (out.empty() && !remaining.empty()) {
        out.emplace_back(remaining, remaining, CandidateType::Placeholder);
    }
    perf_logf("core group23_segment: remaining='%s' results=%zu total=%.3fms",
              remaining.c_str(), out.size(), perf_now_ms() - perf_t0);
    return out;
}

// 动态分段组词：把 code 按「每字 2/3 码」枚举全部可成立的分段（每段都能精确
// 查到单字），组合出词候选。生成「全首选」+「逐段换备选」两类组合，按段内
// 位次和排序，去重后截断到 candidate_count 个。编码为纯字母（ASCII），直接按
// 字节切分。
std::vector<Candidate> InputEngine::group23_combined_candidates(const std::string& code) {
    const double perf_t0 = perf_now_ms();
    int perf_exact_queries = 0;  // chars_of 实际发起的精确查字次数（缓存未命中）
    std::vector<Candidate> out;
    size_t n = code.size();
    if (n < 4 || n > 24) return out;  // 单字交给前缀查询；24 码为防御上限

    // 子串 → 精确单字候选（懒加载，跨分段复用）
    std::map<std::string, std::vector<Candidate>> chunk_chars;
    auto chars_of = [&](const std::string& chunk) -> const std::vector<Candidate>& {
        auto it = chunk_chars.find(chunk);
        if (it == chunk_chars.end()) {
            ++perf_exact_queries;
            QueryResult r = dict_.GetExactCodeChars(chunk, 1);
            it = chunk_chars.emplace(chunk, std::move(r.candidates)).first;
        }
        return it->second;
    };

    struct Combo {
        int rank = 0;                     // 各段位次之和，越小越靠前
        std::string text;
        std::vector<std::string> parts;   // 逐字拆分（供字频统计）
    };
    std::vector<Combo> combos;
    std::vector<const std::vector<Candidate>*> chunk_lists;  // 当前分段的各段候选

    std::function<void(size_t)> dfs = [&](size_t pos) {
        if (pos == n) {
            // 完整分段：全首选 + 逐段换备选
            auto emit = [&](const std::vector<int>& idx) {
                Combo cb;
                for (size_t i = 0; i < idx.size(); ++i) {
                    const Candidate& c = (*chunk_lists[i])[idx[i]];
                    cb.text += c.text;
                    cb.parts.push_back(c.text);
                    cb.rank += idx[i];
                }
                combos.push_back(std::move(cb));
            };
            std::vector<int> top(chunk_lists.size(), 0);
            emit(top);
            int alt = std::max(1, config_.candidate_count);
            for (size_t i = 0; i < chunk_lists.size(); ++i) {
                int limit = std::min(alt, static_cast<int>(chunk_lists[i]->size()));
                for (int v = 1; v < limit; ++v) {
                    std::vector<int> idx = top;
                    idx[i] = v;
                    emit(idx);
                }
            }
            return;
        }
        for (size_t len : {size_t{2}, size_t{3}}) {
            if (pos + len > n) continue;
            const auto& chars = chars_of(code.substr(pos, len));
            if (chars.empty()) continue;
            chunk_lists.push_back(&chars);
            dfs(pos + len);
            chunk_lists.pop_back();
        }
    };
    dfs(0);

    std::stable_sort(combos.begin(), combos.end(), [](const Combo& a, const Combo& b) {
        if (a.rank != b.rank) return a.rank < b.rank;
        return a.text < b.text;
    });
    int cap = std::max(1, config_.candidate_count);
    std::vector<std::string> seen;
    for (auto& cb : combos) {
        if (std::find(seen.begin(), seen.end(), cb.text) != seen.end()) continue;
        if (static_cast<int>(out.size()) >= cap) break;
        seen.push_back(cb.text);
        hanzi_frequency_parts_by_candidate_[cb.text] = std::move(cb.parts);
        out.emplace_back(code, cb.text, CandidateType::Wb);
    }
    perf_logf("core group23_combined: code='%s' exact_queries=%d combos=%zu total=%.3fms",
              code.c_str(), perf_exact_queries, out.size(), perf_now_ms() - perf_t0);
    return out;
}

void InputEngine::group23_enter_creating() {
    group23_creating_ = true;
    group23_manual_ = true;  // 手动进入：锁定造词流程，不自动回落
    group23_picked_.clear();
    cur_page_ = 1;
    mark_text();
    refresh_candidates_window();
}

void InputEngine::group23_exit_creating() {
    group23_creating_ = false;
    group23_manual_ = false;
    group23_escape_hold_ = true;  // 编码不变时不再自动进入（避免 Esc 后立刻重进）
    group23_picked_.clear();
    cur_page_ = 1;
    mark_text();
    refresh_candidates_window();
}

void InputEngine::group23_pick(const Candidate& candidate) {
    group23_picked_.emplace_back(candidate.code, candidate.text);
    cur_page_ = 1;
    if (group23_remaining_code().empty()) {
        group23_finish();
        return;
    }
    mark_text();
    refresh_candidates_window();
}

void InputEngine::group23_finish() {
    std::string code = original_string_;
    std::string text;
    std::vector<std::string> parts;
    for (const auto& p : group23_picked_) {
        text += p.second;
        parts.push_back(p.second);
    }
    group23_creating_ = false;
    group23_manual_ = false;
    group23_picked_.clear();
    if (code.empty() || text.empty()) {
        clean();
        return;
    }
    dict_.SaveUserWord(code, text);  // 持久化用户词（失败不阻断上屏）
    hanzi_frequency_parts_by_candidate_[text] = std::move(parts);
    insert_candidate(Candidate(code, text, CandidateType::User));  // 上屏 + 统计 + clean
}

// 组合候选上屏 = 隐式造词：候选文本以组合身份存活且编码即当前输入时，
// 自动存入用户词库（下次同码置顶，与码表词共存；SaveUserWord 自带去重）。
void InputEngine::maybe_save_group23_combo_word(const Candidate& candidate) {
    if (!group23_active() || candidate.text.empty()) return;
    if (candidate.code != original_string_) return;
    if (group23_combo_texts_.find(candidate.text) == group23_combo_texts_.end()) return;
    dict_.SaveUserWord(candidate.code, candidate.text);
}

// ---- 翻页 ----
void InputEngine::prev_page() {
    int old = cur_page_;
    cur_page_ = cur_page_ > 1 ? cur_page_ - 1 : 1;
    if (old != cur_page_) refresh_candidates_window();
}
void InputEngine::next_page() {
    int old = cur_page_;
    cur_page_ = has_next_ ? cur_page_ + 1 : cur_page_;
    if (old != cur_page_) refresh_candidates_window();
}

// ---- clean ----
void InputEngine::clean() {
    wubi35_pending_fourth_ = false;
    wubi35_has_space_after_third_ = false;
    group23_creating_ = false;
    group23_manual_ = false;
    group23_escape_hold_ = false;
    group23_picked_.clear();
    group23_combo_texts_.clear();
    hanzi_frequency_parts_by_candidate_.clear();
    original_string_.clear();
    cur_page_ = 1;
    client_.hide_candidates();
    client_.clear_marked_text();
}

// ---- insertCandidate / insertText ----
void InputEngine::insert_candidate(const Candidate& candidate) {
    maybe_save_group23_combo_word(candidate);  // 组合候选上屏 = 隐式造词
    CandidateInsertedInfo info;
    info.candidate = candidate;
    info.app_id = client_.bundle_id();
    auto it = hanzi_frequency_parts_by_candidate_.find(candidate.text);
    if (it != hanzi_frequency_parts_by_candidate_.end() && !it->second.empty()) {
        info.hanzi_frequency_parts = it->second;
    }
    remember_dynamic_frequency_if_needed(candidate);
    insert_text(candidate.text);
    if (on_candidate_inserted_) on_candidate_inserted_(info);
}

bool InputEngine::should_concat_with_whitespace(const std::string& last,
                                                const std::string& next) const {
    // 对应 Utils.shouldConcatWithWhitespace
    if (last.empty() || next.empty()) return false;
    auto is_en = [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
    };
    // 判断汉字（简单判断落在 CJK 区间 \u4e00-\u9fa5，UTF-8 三字节 E4..E9 起始范围内）
    auto starts_cjk = [](const std::string& s) {
        if (s.size() < 3) return false;
        unsigned char b0 = static_cast<unsigned char>(s[0]);
        unsigned char b1 = static_cast<unsigned char>(s[1]);
        unsigned char b2 = static_cast<unsigned char>(s[2]);
        if ((b0 & 0xF0) != 0xE0) return false;
        // 计算码点
        unsigned int cp = ((b0 & 0x0F) << 12) | ((b1 & 0x3F) << 6) | (b2 & 0x3F);
        return cp >= 0x4E00 && cp <= 0x9FA5;
    };
    auto ends_cjk = [&](const std::string& s) {
        std::string suf = utf8_suffix(s, 1);
        return starts_cjk(suf);
    };
    // last 末尾英数 + next 开头中文
    unsigned char last_back = static_cast<unsigned char>(last.back());
    if (is_en(last_back) && starts_cjk(next)) return true;
    // last 末尾中文 + next 开头英数
    unsigned char next_front = static_cast<unsigned char>(next.front());
    if (ends_cjk(last) && is_en(next_front)) return true;
    return false;
}

void InputEngine::insert_text(const std::string& text) {
    if (utf8_length(text) > 0) {
        std::string new_text = text;
        if (config_.enable_whitespace_between_zh_en &&
            should_concat_with_whitespace(last_input_text_, text)) {
            new_text = " " + new_text;
        }
        const double perf_t0 = perf_now_ms();
        client_.insert_text(new_text);
        perf_logf("core insert_text: '%s' total=%.3fms",
                  new_text.c_str(), perf_now_ms() - perf_t0);
        char last_char = new_text.empty() ? 0 : new_text.back();
        last_input_is_number_ = (last_char >= '0' && last_char <= '9');
    }
    clean();
}

void InputEngine::insert_origin_text() {
    if (utf8_length(original_string_) > 0) {
        insert_text(original_string_);
    }
}

void InputEngine::commit_original_text_as_uppercase() {
    if (original_string_.empty()) return;
    insert_text(to_upper(original_string_));
}

// ---- updateCandidates ----
void InputEngine::update_candidates() {
    const double perf_t0 = perf_now_ms();
    hanzi_frequency_parts_by_candidate_.clear();
    group23_combo_texts_.clear();

    // 二三组词造词选字中：候选 = 剩余编码前 2/3 码的精确单字，单页展示
    //（剩余恰为 3 码时 3 码字优先，见 group23_segment_candidates）。
    // 未选字的造词态（回退态）不走此分支——先算普通候选再决定是否回退。
    if (group23_creating_ && !group23_picked_.empty()) {
        candidates_ = group23_segment_candidates();
        has_next_ = false;
        perf_logf("core update_candidates: path=seg_picked total=%.3fms candidates=%zu",
                  perf_now_ms() - perf_t0, candidates_.size());
        return;
    }

    const double perf_tq = perf_now_ms();
    QueryResult r = get_candidates(original_string_, cur_page_);
    const double perf_main_ms = perf_now_ms() - perf_tq;
    has_next_ = r.has_next;
    std::vector<Candidate>& candidates = r.candidates;

    bool wubi_common = input_mode_ == InputMode::ZhHans && config_.code_mode == CodeMode::Wubi &&
                       !is_reverse_lookup_mode() && cur_page_ == 1 &&
                       utf8_length(original_string_) == 4;

    // 52 顶：4 码时候选优先展示 2+2
    if (wubi_common && current_wubi_ding_mode() == WubiDingMode::Ding52) {
        auto combo = wubi52_combo(original_string_);
        if (combo) {
            auto pair = wubi52_pair(original_string_);
            if (pair.first && pair.second) {
                hanzi_frequency_parts_by_candidate_[combo->text] = {pair.first->text,
                                                                    pair.second->text};
            }
            std::vector<Candidate> merged;
            merged.push_back(*combo);
            for (const auto& c : candidates) {
                if (c.text == combo->text) continue;
                merged.push_back(c);
            }
            candidates_ = std::move(merged);
            perf_logf("core update_candidates: path=ding52 total=%.3fms main_query=%.3fms candidates=%zu",
                      perf_now_ms() - perf_t0, perf_main_ms, candidates_.size());
            return;
        }
    }

    // 53 顶：4 码时候选优先展示 3+1
    if (wubi_common && current_wubi_ding_mode() == WubiDingMode::Ding53) {
        std::string prefix3 = utf8_prefix(original_string_, 3);
        std::string suffix1 = utf8_suffix(original_string_, 1);
        QueryResult c3 = get_candidates(prefix3, 1);
        QueryResult c1 = get_candidates(suffix1, 1);
        bool ok3 = !c3.candidates.empty() && c3.candidates.front().type != CandidateType::Placeholder;
        bool ok1 = !c1.candidates.empty() && c1.candidates.front().type != CandidateType::Placeholder;
        if (ok3 && ok1) {
            std::string text = c3.candidates.front().text + c1.candidates.front().text;
            Candidate combo(original_string_, text, CandidateType::Wb);
            hanzi_frequency_parts_by_candidate_[combo.text] = {c3.candidates.front().text,
                                                               c1.candidates.front().text};
            std::vector<Candidate> merged;
            merged.push_back(combo);
            for (const auto& c : candidates) {
                if (c.text == combo.text) continue;
                merged.push_back(c);
            }
            candidates_ = std::move(merged);
            perf_logf("core update_candidates: path=ding53 total=%.3fms main_query=%.3fms candidates=%zu",
                      perf_now_ms() - perf_t0, perf_main_ms, candidates_.size());
            return;
        }
    }

    // 二三组词：动态分段组合候选合并进第 1 页（词库结果在前，组合在后；
    // 52/53 顶与二三组词互斥——激活条件要求顶字关闭，不会同时进入）。
    // 造词回退态（未选字）也要计算组合：下方「普通候选出现即回落」依赖它。
    if (group23_active() && cur_page_ == 1) {
        std::vector<Candidate> combos = group23_combined_candidates(original_string_);
        if (!combos.empty()) {
            std::vector<Candidate> merged;
            for (const auto& c : candidates) {
                if (c.type == CandidateType::Placeholder) continue;  // 无命中占位让位组合
                merged.push_back(c);
            }
            for (const auto& c : combos) {
                bool dup = false;
                for (const auto& m : merged) {
                    if (m.text == c.text) {
                        dup = true;
                        break;
                    }
                }
                if (dup) continue;  // 码表/用户词已有同文本词条：不算组合候选
                group23_combo_texts_.insert(c.text);  // 上屏时隐式造词
                merged.push_back(c);
            }
            candidates = std::move(merged);  // 经引用回写，供下方回退判断与末尾赋值使用
        }
    }

    // 二三组词回退造词：普通候选完全为空（词库与动态组词均未命中）且未 Esc 暂停
    // 时，进入造词回退态显示段候选；普通候选出现时自动回落（手动 / 进入除外）。
    // 选字中的造词在函数开头已返回，不会走到这里。
    if (group23_active() && !group23_escape_hold_ && utf8_length(original_string_) > 0) {
        bool any = false;
        for (const auto& c : candidates) {
            if (c.type != CandidateType::Placeholder) {
                any = true;
                break;
            }
        }
        if (!any && !group23_creating_) {
            group23_creating_ = true;  // 回退态（未选字）
            group23_manual_ = false;
            group23_picked_.clear();
            cur_page_ = 1;
        } else if (any && group23_creating_ && !group23_manual_ && group23_picked_.empty()) {
            group23_creating_ = false;  // 普通候选出现，自动回落
        }
        if (group23_creating_ && group23_picked_.empty()) {
            candidates_ = group23_segment_candidates();
            has_next_ = false;
            perf_logf("core update_candidates: path=seg_fallback total=%.3fms main_query=%.3fms candidates=%zu",
                      perf_now_ms() - perf_t0, perf_main_ms, candidates_.size());
            return;
        }
    }

    perf_logf("core update_candidates: path=normal total=%.3fms main_query=%.3fms candidates=%zu",
              perf_now_ms() - perf_t0, perf_main_ms, candidates.size());
    candidates_ = std::move(candidates);
}

// ---- refreshCandidatesWindow ----
void InputEngine::refresh_candidates_window() {
    // 配置热切换可能让造词态失去激活条件（如中途开启顶字），静默回落普通输入
    if (group23_creating_ && !group23_active()) {
        group23_creating_ = false;
        group23_picked_.clear();
    }
    update_candidates();

    // 满 4 码唯一候选自动上屏（二三组词下禁用：4 码可能是词的中途）
    if (!is_reverse_lookup_mode() && !group23_active() && config_.wubi_auto_commit &&
        candidates_.size() == 1 && utf8_length(original_string_) >= 4 &&
        candidates_.front().type != CandidateType::Placeholder) {
        bool ding53_block = current_wubi_ding_mode() == WubiDingMode::Ding53 &&
                            config_.code_mode == CodeMode::Wubi &&
                            utf8_length(original_string_) == 4;
        if (!ding53_block) {
            insert_candidate(candidates_.front());
            return;
        }
    }
    if (config_.candidates_direction == CandidatesDirection::None && !is_reverse_lookup_mode()) {
        client_.hide_candidates();
        return;
    }
    if (!config_.show_code_in_window && candidates_.empty()) {
        client_.hide_candidates();
        return;
    }
    CandidatesView view;
    view.list = candidates_;
    view.original_string = display_original_string();
    view.has_prev = cur_page_ > 1;
    view.has_next = has_next_;
    const double perf_tc = perf_now_ms();
    view.caret = client_.get_caret_rect();
    const double perf_caret_ms = perf_now_ms() - perf_tc;
    const double perf_ts = perf_now_ms();
    client_.show_candidates(view);
    perf_logf("core show_candidates: n=%zu caret=%.3fms show=%.3fms",
              view.list.size(), perf_caret_ms, perf_now_ms() - perf_ts);
}

// ======================= handlers =======================

std::optional<bool> InputEngine::hotkey_handler(const KeyEvent& e) {
    // control + 数字：调整候选到首位
    if (e.is_modifier_change) return std::nullopt;
    // 造词中禁用置首：候选是单字而 query 是整段编码，置首会误写用户词
    if (group23_creating_) return std::nullopt;
    int num;
    if (!e.is_digit(num)) return std::nullopt;
    if (e.control && !e.shift && !e.option && !e.command && num > 0 &&
        num <= static_cast<int>(candidates_.size())) {
        dict_.SetCandidateToFirst(original_string_, candidates_[num - 1]);
        cur_page_ = 1;
        refresh_candidates_window();
        return true;
    }
    return std::nullopt;
}

std::optional<bool> InputEngine::caps_lock_handler(const KeyEvent& e) {
    // CapsLock 状态切换事件
    if (e.is_modifier_change && e.changed_modifier == SpecialKey::CapsLock) {
        if (e.caps_lock && !original_string_.empty()) {
            commit_original_text_as_uppercase();
            // 不切换输入模式：CapsLock 灯亮由系统管理，用户期望的是
            // "上屏大写字符 + CapsLock 灯亮"，而非切到英文模式。
            return true;
        }
        return false;
    }

    if (!(input_mode_ == InputMode::ZhHans && e.caps_lock && !e.text.empty())) {
        return std::nullopt;
    }
    if (e.command || e.control || e.option) {
        return std::nullopt;
    }
    if (!e.is_alphabet()) {
        return std::nullopt;
    }
    if (!original_string_.empty()) {
        commit_original_text_as_uppercase();
        return true;
    }
    insert_text(to_upper(e.text));
    return true;
}

std::optional<bool> InputEngine::flag_changed_handler(const KeyEvent& e) {
    // CapsLock 由 handler 链中在前的 caps_lock_handler 统一处理，此处不再重复调用。
    // 修饰键单击切换中英文（时序由平台层检测后置位 toggle_input_mode_request）
    if (!config_.disable_en_mode && e.toggle_input_mode_request) {
        insert_text(original_string_);
        toggle_input_mode();
        return true;
    }
    // 修饰键变化事件只用于切换中英文，其它不处理
    if (e.is_modifier_change) {
        return false;
    }
    // 带 Command/Control/Option 的组合键不处理
    if (e.command || e.control || e.option) {
        return false;
    }
    return std::nullopt;
}

std::optional<bool> InputEngine::en_mode_handler(const KeyEvent& e) {
    if (input_mode_ == InputMode::EnUS) {
        return false;
    }
    return std::nullopt;
}

std::optional<bool> InputEngine::predictor_handler(const KeyEvent& e) {
    // 数字后输入 "." 自动转小数点
    if (config_.enable_dot_after_number && e.text == "." && last_input_is_number_) {
        insert_text(".");
        last_input_is_number_ = false;
        return true;
    }
    last_input_is_number_ = false;
    last_input_text_ = client_.get_previous_text();
    return std::nullopt;
}

std::optional<bool> InputEngine::page_key_handler(const KeyEvent& e) {
    if (input_mode_ == InputMode::ZhHans && utf8_length(original_string_) > 0) {
        bool horizontal = config_.candidates_direction == CandidatesDirection::Horizontal;
        bool vertical = config_.candidates_direction == CandidatesDirection::Vertical;
        bool need_next = e.text == "=" ||
                         (e.special == SpecialKey::DownArrow && horizontal) ||
                         (e.special == SpecialKey::RightArrow && vertical);
        if (need_next) {
            int old = cur_page_;
            cur_page_ = has_next_ ? cur_page_ + 1 : cur_page_;
            if (old != cur_page_) refresh_candidates_window();
            return true;
        }
        bool need_prev = e.text == "-" ||
                         (e.special == SpecialKey::UpArrow && horizontal) ||
                         (e.special == SpecialKey::LeftArrow && vertical);
        if (need_prev) {
            int old = cur_page_;
            cur_page_ = cur_page_ > 1 ? cur_page_ - 1 : 1;
            if (old != cur_page_) refresh_candidates_window();
            return true;
        }
    }
    return std::nullopt;
}

std::optional<bool> InputEngine::group23_handler(const KeyEvent& e) {
    if (!group23_active()) return std::nullopt;

    // ---- 造词模式 ----
    if (group23_creating_) {
        if (e.special == SpecialKey::Backspace) {
            if (!group23_picked_.empty()) {
                group23_picked_.pop_back();  // 撤销最近选定的字，其编码回到剩余区
                cur_page_ = 1;
                mark_text();
                refresh_candidates_window();
            } else if (!original_string_.empty()) {
                set_original_string(utf8_drop_last(original_string_));
            }
            return true;
        }
        if (e.special == SpecialKey::Escape) {
            group23_exit_creating();  // 放弃造词，回到普通输入（编码保留）
            return true;
        }
        if (e.special == SpecialKey::Enter) {
            insert_text(original_string_);  // 原码上屏并退出（clean 重置造词态）
            return true;
        }
        if (e.special == SpecialKey::Space) {
            if (!candidates_.empty() && candidates_.front().type != CandidateType::Placeholder) {
                group23_pick(candidates_.front());
            }
            return true;
        }
        int number;
        if (e.is_digit(number)) {
            int index = number - 1;
            if (index >= 0 && index < static_cast<int>(candidates_.size()) &&
                candidates_[index].type != CandidateType::Placeholder) {
                group23_pick(candidates_[index]);
            }
            return true;  // 越界：消费不动作
        }
        if (str_is_all_alpha(e.text)) {
            set_original_string(original_string_ + e.text);
            return true;
        }
        if (!e.text.empty()) return true;  // 造词中其他标点（含 /）：消费忽略
        return std::nullopt;
    }

    // ---- 普通模式：组字区非空（至少一个完整 2 码段）时 / 强制进入造词 ----
    if (e.text == "/" && utf8_length(original_string_) >= 2) {
        group23_enter_creating();
        return true;
    }
    return std::nullopt;
}

std::optional<bool> InputEngine::delete_key_handler(const KeyEvent& e) {
    if (e.special == SpecialKey::Backspace) {
        if (wubi35_pending_fourth_) {
            wubi35_pending_fourth_ = false;
            wubi35_has_space_after_third_ = false;
            mark_text();
            if (utf8_length(original_string_) > 0) refresh_candidates_window();
            return true;
        }
        if (wubi35_has_space_after_third_ && utf8_length(original_string_) == 3) {
            wubi35_has_space_after_third_ = false;
            mark_text();
            if (utf8_length(original_string_) > 0) refresh_candidates_window();
            return true;
        }
        if (utf8_length(original_string_) > 0) {
            std::string next = utf8_drop_last(original_string_);
            wubi35_pending_fourth_ = false;
            if (utf8_length(next) < 3) {
                wubi35_has_space_after_third_ = false;
            }
            set_original_string(next);
            return true;
        }
        return false;
    }
    return std::nullopt;
}

std::optional<bool> InputEngine::wubi52_ding_handler(const KeyEvent& e) {
    if (!(input_mode_ == InputMode::ZhHans && current_wubi_ding_mode() == WubiDingMode::Ding52 &&
          config_.code_mode == CodeMode::Wubi && !is_reverse_lookup_mode() && !e.text.empty())) {
        return std::nullopt;
    }

    if (e.text == ";" && utf8_length(original_string_) > 0) {
        if (candidates_.size() <= 1) {
            return true;
        }
        insert_candidate(candidates_[1]);
        return true;
    }

    if (utf8_length(original_string_) != 4) {
        return std::nullopt;
    }

    if (e.special == SpecialKey::Space) {
        auto combo = wubi52_combo(original_string_);
        if (combo) {
            insert_candidate(*combo);
            return true;
        }
        return std::nullopt;
    }

    int number;
    if (e.is_digit(number) && number >= 2) {
        return std::nullopt;
    }

    if (!e.is_alphabet()) {
        return std::nullopt;
    }

    return commit_wubi52_leading_pair_and_carry(e.text) ? std::optional<bool>(true)
                                                        : std::nullopt;
}

std::optional<bool> InputEngine::wubi53_ding_handler(const KeyEvent& e) {
    if (!(input_mode_ == InputMode::ZhHans && current_wubi_ding_mode() == WubiDingMode::Ding53 &&
          config_.code_mode == CodeMode::Wubi && !is_reverse_lookup_mode())) {
        return std::nullopt;
    }

    auto commit_code = [&](const std::string& code) -> bool {
        QueryResult r = get_candidates(code, 1);
        if (!r.candidates.empty() && r.candidates.front().type != CandidateType::Placeholder) {
            insert_candidate(r.candidates.front());
            return true;
        }
        return false;
    };
    auto commit_exact4 = [&](const std::string& code) -> bool {
        QueryResult r = get_candidates(code, 1);
        for (const auto& c : r.candidates) {
            if (c.type == CandidateType::Placeholder) continue;
            insert_candidate(c);
            return true;
        }
        return false;
    };

    if (utf8_length(original_string_) != 4) return std::nullopt;
    if (e.text.empty()) return std::nullopt;

    if (e.text == ";") {
        return commit_exact4(original_string_) ? std::optional<bool>(true) : std::nullopt;
    }

    std::string prefix3 = utf8_prefix(original_string_, 3);
    std::string carry = utf8_suffix(original_string_, 1);

    if (!e.is_alphabet()) {
        return std::nullopt;
    }

    if (commit_code(prefix3)) {
        set_original_string(carry + e.text);
        return true;
    }
    return std::nullopt;
}

std::optional<bool> InputEngine::wubi35_ding_handler(const KeyEvent& e) {
    if (!(input_mode_ == InputMode::ZhHans && current_wubi_ding_mode() == WubiDingMode::Ding35 &&
          config_.code_mode == CodeMode::Wubi && !is_reverse_lookup_mode())) {
        wubi35_pending_fourth_ = false;
        wubi35_has_space_after_third_ = false;
        return std::nullopt;
    }

    // 3 码时的空格逻辑
    if (e.special == SpecialKey::Space && utf8_length(original_string_) == 3) {
        if (wubi35_pending_fourth_) {
            wubi35_pending_fourth_ = false;
            wubi35_has_space_after_third_ = false;
            if (!candidates_.empty() && candidates_.front().type != CandidateType::Placeholder) {
                insert_candidate(candidates_.front());
            }
        } else {
            wubi35_pending_fourth_ = true;
            wubi35_has_space_after_third_ = true;
            mark_text();
            if (utf8_length(original_string_) > 0) refresh_candidates_window();
        }
        return true;
    }

    if (e.text.empty() || !e.is_alphabet()) {
        wubi35_pending_fourth_ = false;
        return std::nullopt;
    }

    if (utf8_length(original_string_) == 3) {
        if (wubi35_pending_fourth_) {
            wubi35_pending_fourth_ = false;
            set_original_string(original_string_ + e.text);
            if (candidates_.size() == 1 && !candidates_.empty() &&
                candidates_.front().type != CandidateType::Placeholder) {
                insert_candidate(candidates_.front());
            }
            return true;
        }
        if (!candidates_.empty() && candidates_.front().type != CandidateType::Placeholder) {
            insert_candidate(candidates_.front());
            set_original_string(e.text);
            return true;
        }
    }

    if (wubi35_has_space_after_third_ && utf8_length(original_string_) >= 4) {
        if (!candidates_.empty() && candidates_.front().type != CandidateType::Placeholder) {
            insert_candidate(candidates_.front());
            set_original_string(e.text);
            return true;
        }
    }

    return std::nullopt;
}

std::optional<bool> InputEngine::char_key_handler(const KeyEvent& e) {
    const std::string& string = e.text;

    // ` 键反查
    if (config_.z_key_query && input_mode_ == InputMode::ZhHans && string == "`" &&
        original_string_.empty()) {
        set_original_string("`");
        return true;
    }

    bool is_alpha = str_is_all_alpha(string);
    if (utf8_length(original_string_) <= 0 && !is_alpha) {
        return std::nullopt;
    }
    if (is_alpha) {
        set_original_string(original_string_ + string);
        return true;
    }
    return std::nullopt;
}

std::optional<bool> InputEngine::number_key_handler(const KeyEvent& e) {
    int pos;
    if (e.is_digit(pos)) {
        if (utf8_length(original_string_) > 0) {
            int index = pos - 1;
            if (index >= 0 && index < static_cast<int>(candidates_.size())) {
                insert_candidate(candidates_[index]);
            } else {
                set_original_string(original_string_ + e.text);
            }
            return true;
        }
        last_input_is_number_ = true;
        if (config_.enable_whitespace_between_zh_en &&
            should_concat_with_whitespace(last_input_text_, e.text)) {
            insert_text(" ");
        }
    }
    return std::nullopt;
}

std::optional<bool> InputEngine::esc_key_handler(const KeyEvent& e) {
    if (e.special == SpecialKey::Escape && utf8_length(original_string_) > 0) {
        clean();
        return true;
    }
    return std::nullopt;
}

std::optional<bool> InputEngine::enter_key_handler(const KeyEvent& e) {
    if (e.special == SpecialKey::Enter && utf8_length(original_string_) > 0) {
        insert_text(original_string_);
        return true;
    }
    return std::nullopt;
}

std::optional<bool> InputEngine::space_key_handler(const KeyEvent& e) {
    if (e.special == SpecialKey::Space && utf8_length(original_string_) > 0) {
        if (config_.z_key_query && input_mode_ == InputMode::ZhHans && original_string_ == "`") {
            auto conv = punctuation_.conversion("`");
            insert_text(conv.value_or("·"));
            return true;
        }
        if (!candidates_.empty()) {
            insert_candidate(candidates_.front());
        }
        return true;
    }
    return std::nullopt;
}

std::optional<bool> InputEngine::punctuation_key_handler(const KeyEvent& e) {
    const std::string& string = e.text;
    if (input_mode_ != InputMode::ZhHans) return std::nullopt;
    if (string.empty()) return std::nullopt;

    std::string trigger(1, config_.temp_en_trigger);
    bool enter_temp_en =
        (!config_.disable_temp_en_mode && utf8_length(original_string_) <= 0 && string == trigger) ||
        (string != trigger && !original_string_.empty() &&
         original_string_[0] == config_.temp_en_trigger);
    if (enter_temp_en) {
        set_original_string(original_string_ + string);
        return true;
    }

    auto result = punctuation_.conversion(string);
    if (result) {
        if (config_.enable_punctuation_commit && utf8_length(original_string_) > 0 &&
            !candidates_.empty() && candidates_.front().type != CandidateType::Placeholder) {
            Candidate first = candidates_.front();
            maybe_save_group23_combo_word(first);  // 组合候选经标点上屏同样视为造词
            remember_dynamic_frequency_if_needed(first);
            std::string committed = first.text + *result;
            CandidateInsertedInfo info;
            info.candidate = first;
            info.app_id = client_.bundle_id();
            insert_text(committed);
            if (on_candidate_inserted_) on_candidate_inserted_(info);
            return true;
        }
        insert_text(*result);
        return true;
    }
    return std::nullopt;
}

// ---- 主入口，对应 handle(_:client:) ----
bool InputEngine::handle_key(const KeyEvent& e) {
    using H = std::optional<bool> (InputEngine::*)(const KeyEvent&);
    static const H handlers[] = {
        &InputEngine::hotkey_handler,      &InputEngine::caps_lock_handler,
        &InputEngine::flag_changed_handler, &InputEngine::en_mode_handler,
        &InputEngine::predictor_handler,   &InputEngine::page_key_handler,
        &InputEngine::group23_handler,     &InputEngine::delete_key_handler,
        &InputEngine::wubi52_ding_handler, &InputEngine::wubi53_ding_handler,
        &InputEngine::wubi35_ding_handler, &InputEngine::char_key_handler,
        &InputEngine::number_key_handler,  &InputEngine::esc_key_handler,
        &InputEngine::enter_key_handler,   &InputEngine::space_key_handler,
        &InputEngine::punctuation_key_handler,
    };
    const double perf_t0 = perf_now_ms();
    for (H h : handlers) {
        std::optional<bool> r = (this->*h)(e);
        if (r.has_value()) {
            perf_logf("core handle_key: text='%s' special=%d total=%.3fms handled=%d",
                      e.text.c_str(), (int)e.special, perf_now_ms() - perf_t0,
                      r.value() ? 1 : 0);
            return r.value();
        }
    }
    perf_logf("core handle_key: text='%s' special=%d total=%.3fms handled=0",
              e.text.c_str(), (int)e.special, perf_now_ms() - perf_t0);
    return false;
}

}  // namespace fire
