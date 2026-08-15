//
//  状态机测试，对应 FireInputController.swift 的核心路径
//
#include "test_util.h"
#include "fire/dict_local_impl.h"
#include "fire/input_engine.h"

#include <memory>

using namespace fire;

static std::string engine_db_path() { return "test_engine.sqlite"; }

static void seed_engine() {
    build_test_db(engine_db_path(), {
        // 单字/词
        {"a", "工", "wb", "a"},
        {"aa", "式", "wb", "aa"},
        {"aaa", "工", "wb", "aaa"},
        {"aaaa", "工", "wb", "aaaa"},
        {"aaad", "工期", "wb", "aaad"},
        {"aaad", "工地", "wb", "aaad"},  // 让 aaad 有多个候选，验证输入第4码后保持组字态
        {"s", "王", "wb", "s"},
        {"ss", "林", "wb", "ss"},
        {"d", "大", "wb", "d"},
        {"f", "土", "wb", "f"},
        {"dd", "石", "wb", "dd"},
        // 52 顶：前2码 gg=五, 后2码 hh=目
        {"gg", "五", "wb", "gg"},
        {"hh", "目", "wb", "hh"},
        {"gghh", "瞐", "wb", "gghh"},
        // 53 顶：前3码 www=人, 第4码 f=土
        {"www", "人", "wb", "www"},
        {"wwwf", "�突", "wb", "wwwf"},
        // 反查
        {"ss", "林", "py", "lin"},
    });
}

static KeyEvent alpha(const std::string& s) {
    KeyEvent e;
    e.text = s;
    return e;
}
static KeyEvent digit(const std::string& s) {
    KeyEvent e;
    e.text = s;
    return e;
}
static KeyEvent space() {
    KeyEvent e;
    e.special = SpecialKey::Space;
    return e;
}
static KeyEvent backspace() {
    KeyEvent e;
    e.special = SpecialKey::Backspace;
    return e;
}
static KeyEvent enter() {
    KeyEvent e;
    e.special = SpecialKey::Enter;
    return e;
}
static KeyEvent esc() {
    KeyEvent e;
    e.special = SpecialKey::Escape;
    return e;
}

static Config make_cfg() {
    Config cfg;
    cfg.db_path = engine_db_path();
    cfg.code_mode = CodeMode::Wubi;
    cfg.candidate_count = 5;
    return cfg;
}

TEST_CASE(engine_alpha_input_builds_original) {
    seed_engine();
    Config cfg = make_cfg();
    DictLocalImpl svc(std::make_unique<DictManager>(cfg), nullptr);
    FakeClient client;
    InputEngine eng(cfg, svc, client);

    CHECK(eng.handle_key(alpha("a")));
    CHECK_STR_EQ(eng.original_string(), "a");
    CHECK(eng.handle_key(alpha("a")));
    CHECK_STR_EQ(eng.original_string(), "aa");
    CHECK(client.candidates_visible);
    CHECK(eng.candidates().size() >= 1);
}

TEST_CASE(engine_space_commits_first_candidate) {
    seed_engine();
    Config cfg = make_cfg();
    DictLocalImpl svc(std::make_unique<DictManager>(cfg), nullptr);
    FakeClient client;
    InputEngine eng(cfg, svc, client);

    eng.handle_key(alpha("a"));
    eng.handle_key(alpha("a"));  // aa -> 式
    CHECK(eng.handle_key(space()));
    CHECK_STR_EQ(client.last_insert, "式");
    // 上屏后清空
    CHECK_STR_EQ(eng.original_string(), "");
    CHECK(!client.candidates_visible);
}

TEST_CASE(engine_number_selects_candidate) {
    seed_engine();
    Config cfg = make_cfg();
    DictLocalImpl svc(std::make_unique<DictManager>(cfg), nullptr);
    FakeClient client;
    InputEngine eng(cfg, svc, client);

    eng.handle_key(alpha("a"));  // a -> 候选含 工/式/工期...
    size_t n = eng.candidates().size();
    CHECK(n >= 1);
    std::string want = eng.candidates()[0].text;
    CHECK(eng.handle_key(digit("1")));
    CHECK_STR_EQ(client.last_insert, want);
    CHECK_STR_EQ(eng.original_string(), "");
}

TEST_CASE(engine_backspace_deletes) {
    seed_engine();
    Config cfg = make_cfg();
    DictLocalImpl svc(std::make_unique<DictManager>(cfg), nullptr);
    FakeClient client;
    InputEngine eng(cfg, svc, client);

    eng.handle_key(alpha("a"));
    eng.handle_key(alpha("a"));
    CHECK_STR_EQ(eng.original_string(), "aa");
    CHECK(eng.handle_key(backspace()));
    CHECK_STR_EQ(eng.original_string(), "a");
    CHECK(eng.handle_key(backspace()));
    CHECK_STR_EQ(eng.original_string(), "");
    // 空串时 backspace 不消费
    CHECK(!eng.handle_key(backspace()));
}

TEST_CASE(engine_enter_commits_original) {
    seed_engine();
    Config cfg = make_cfg();
    DictLocalImpl svc(std::make_unique<DictManager>(cfg), nullptr);
    FakeClient client;
    InputEngine eng(cfg, svc, client);

    eng.handle_key(alpha("a"));
    eng.handle_key(alpha("b"));  // b 非字母? b是字母, original=ab
    CHECK(eng.handle_key(enter()));
    CHECK_STR_EQ(client.last_insert, "ab");
    CHECK_STR_EQ(eng.original_string(), "");
}

TEST_CASE(engine_esc_clears) {
    seed_engine();
    Config cfg = make_cfg();
    DictLocalImpl svc(std::make_unique<DictManager>(cfg), nullptr);
    FakeClient client;
    InputEngine eng(cfg, svc, client);

    eng.handle_key(alpha("a"));
    eng.handle_key(alpha("a"));
    CHECK(eng.handle_key(esc()));
    CHECK_STR_EQ(eng.original_string(), "");
    CHECK_STR_EQ(client.last_insert, "");  // esc 不上屏
}

TEST_CASE(engine_en_mode_passthrough) {
    seed_engine();
    Config cfg = make_cfg();
    DictLocalImpl svc(std::make_unique<DictManager>(cfg), nullptr);
    FakeClient client;
    InputEngine eng(cfg, svc, client);
    eng.set_input_mode(InputMode::EnUS, false);
    // 英文模式：字母不被消费
    CHECK(!eng.handle_key(alpha("a")));
    CHECK_STR_EQ(eng.original_string(), "");
}

TEST_CASE(engine_punctuation_commit) {
    seed_engine();
    Config cfg = make_cfg();
    cfg.punctuation_mode = PunctuationMode::ZhHans;
    cfg.enable_punctuation_commit = true;
    DictLocalImpl svc(std::make_unique<DictManager>(cfg), nullptr);
    FakeClient client;
    InputEngine eng(cfg, svc, client);

    eng.handle_key(alpha("a"));
    eng.handle_key(alpha("a"));  // aa -> 式
    std::string first = eng.candidates().front().text;
    // 输入逗号：先上屏首候选，再输出中文逗号
    KeyEvent comma = alpha(",");
    CHECK(eng.handle_key(comma));
    CHECK_STR_EQ(client.last_insert, first + std::string("，"));
}

TEST_CASE(engine_reverse_lookup_flow) {
    seed_engine();
    Config cfg = make_cfg();
    cfg.z_key_query = true;
    DictLocalImpl svc(std::make_unique<DictManager>(cfg), nullptr);
    FakeClient client;
    InputEngine eng(cfg, svc, client);

    CHECK(eng.handle_key(alpha("`")));
    CHECK_STR_EQ(eng.original_string(), "`");
    eng.handle_key(alpha("l"));
    eng.handle_key(alpha("i"));
    eng.handle_key(alpha("n"));  // `lin
    CHECK_STR_EQ(eng.original_string(), "`lin");
    CHECK(eng.candidates().size() >= 1);
    CHECK_STR_EQ(eng.candidates().front().text, "林");
}

TEST_CASE(engine_wubi52_ding_combo_on_space) {
    seed_engine();
    Config cfg = make_cfg();
    cfg.wubi_ding_mode = WubiDingMode::Ding52;
    DictLocalImpl svc(std::make_unique<DictManager>(cfg), nullptr);
    FakeClient client;
    InputEngine eng(cfg, svc, client);

    eng.handle_key(alpha("g"));
    eng.handle_key(alpha("g"));
    eng.handle_key(alpha("h"));
    eng.handle_key(alpha("h"));  // gghh
    CHECK_STR_EQ(eng.original_string(), "gghh");
    // 首候选应为 2+2 组合 "五目"
    CHECK_STR_EQ(eng.candidates().front().text, "五目");
    // 空格上屏组合
    CHECK(eng.handle_key(space()));
    CHECK_STR_EQ(client.last_insert, "五目");
}

TEST_CASE(engine_wubi53_ding_combo_shown) {
    seed_engine();
    Config cfg = make_cfg();
    cfg.wubi_ding_mode = WubiDingMode::Ding53;
    DictLocalImpl svc(std::make_unique<DictManager>(cfg), nullptr);
    FakeClient client;
    InputEngine eng(cfg, svc, client);

    eng.handle_key(alpha("w"));
    eng.handle_key(alpha("w"));
    eng.handle_key(alpha("w"));
    eng.handle_key(alpha("f"));  // wwwf
    CHECK_STR_EQ(eng.original_string(), "wwwf");
    // 首候选应为 3+1 组合 "人土"
    CHECK_STR_EQ(eng.candidates().front().text, "人土");
}

TEST_CASE(engine_wubi35_ding_space_pending) {
    seed_engine();
    Config cfg = make_cfg();
    cfg.wubi_ding_mode = WubiDingMode::Ding35;
    DictLocalImpl svc(std::make_unique<DictManager>(cfg), nullptr);
    FakeClient client;
    InputEngine eng(cfg, svc, client);

    eng.handle_key(alpha("a"));
    eng.handle_key(alpha("a"));
    eng.handle_key(alpha("a"));  // aaa (3码)
    CHECK_STR_EQ(eng.original_string(), "aaa");
    // 第一次空格：进入 pending，展示下划线占位，不上屏
    CHECK(eng.handle_key(space()));
    CHECK_STR_EQ(client.last_insert, "");
    CHECK_STR_EQ(eng.original_string(), "aaa");
    // 继续输入第4码 d -> aaad
    CHECK(eng.handle_key(alpha("d")));
    CHECK_STR_EQ(eng.original_string(), "aaad");
}

// ======================= 二三组词（动态组词 + 造词） =======================

static std::string engine23_db_path() { return "test_engine23.sqlite"; }

static void seed_engine23() {
    build_test_db(engine23_db_path(), {
        {"th", "我", "wb", "th"},
        {"kb", "们", "wb", "kb"},
        {"thkb", "我们", "wb", "thkb"},  // 码表词（编码 = 字码拼接）
        {"ds", "山", "wb", "ds"},
        {"dhg", "泉", "wb", "dhg"},
        {"hg", "水", "wb", "hg"},
        {"fk", "万", "wb", "fk"},
        {"oau", "历", "wb", "oau"},
        {"oa", "偶", "wb", "oa"},  // 与 oau 同前缀的 2 码字：验证剩余 3 码时 3 码字优先
    });
}

static Config make_cfg23() {
    Config cfg;
    cfg.db_path = engine23_db_path();
    cfg.code_mode = CodeMode::Wubi;
    cfg.candidate_count = 5;
    cfg.enable_23_group_words = true;
    return cfg;
}

static KeyEvent slash() {
    KeyEvent e;
    e.text = "/";
    return e;
}

static void type_str(InputEngine& eng, const std::string& s) {
    for (char c : s) eng.handle_key(alpha(std::string(1, c)));
}

TEST_CASE(engine23_dynamic_combo) {
    seed_engine23();
    Config cfg = make_cfg23();
    DictLocalImpl svc(std::make_unique<DictManager>(cfg), nullptr);
    FakeClient client;
    InputEngine eng(cfg, svc, client);

    type_str(eng, "dsdhghg");
    CHECK_STR_EQ(eng.original_string(), "dsdhghg");
    // 码表无「山泉水」，动态分段 ds+dhg+hg 组合出词（首候选）
    CHECK_STR_EQ(eng.candidates().front().text, "山泉水");
    CHECK(eng.handle_key(space()));
    CHECK_STR_EQ(client.last_insert, "山泉水");
    CHECK_STR_EQ(eng.original_string(), "");
}

TEST_CASE(engine23_table_word_dedup_with_combo) {
    seed_engine23();
    Config cfg = make_cfg23();
    DictLocalImpl svc(std::make_unique<DictManager>(cfg), nullptr);
    FakeClient client;
    InputEngine eng(cfg, svc, client);

    type_str(eng, "thkb");
    // 码表词「我们」与动态组合「我们」去重：只出现一次且居首
    CHECK_STR_EQ(eng.candidates().front().text, "我们");
    int count = 0;
    for (const auto& c : eng.candidates()) {
        if (c.text == "我们") count++;
    }
    CHECK_EQ(count, 1);
}

TEST_CASE(engine23_auto_commit_suppressed) {
    seed_engine23();
    Config cfg = make_cfg23();
    cfg.wubi_auto_commit = true;  // 4 码唯一候选也不允许自动上屏（词可能未打完）
    DictLocalImpl svc(std::make_unique<DictManager>(cfg), nullptr);
    FakeClient client;
    InputEngine eng(cfg, svc, client);

    type_str(eng, "thkb");
    CHECK_EQ(eng.candidates().size(), (size_t)1);  // 唯一候选「我们」
    CHECK_STR_EQ(eng.original_string(), "thkb");   // 但未被自动上屏
    CHECK_STR_EQ(client.inserted, "");
    CHECK(eng.handle_key(space()));
    CHECK_STR_EQ(client.last_insert, "我们");
}

TEST_CASE(engine23_slash_manual_creating) {
    seed_engine23();
    Config cfg = make_cfg23();
    DictLocalImpl svc(std::make_unique<DictManager>(cfg), nullptr);
    FakeClient client;
    InputEngine eng(cfg, svc, client);

    type_str(eng, "thkb");
    CHECK_STR_EQ(eng.candidates().front().text, "我们");
    // / 强制进入造词（即使码表已有词条）
    CHECK(eng.handle_key(slash()));
    CHECK_STR_EQ(eng.candidates().front().text, "我");  // 段 th 的精确单字
    CHECK(eng.handle_key(digit("1")));                  // 选「我」
    CHECK_STR_EQ(eng.candidates().front().text, "们");  // 剩余 kb
    CHECK(eng.handle_key(space()));                     // 选「们」→ 完成
    CHECK_STR_EQ(client.last_insert, "我们");
    CHECK_STR_EQ(eng.original_string(), "");
    // 用户词已持久化，与码表词共存且排序置前
    bool saved = false;
    for (const auto& c : svc.GetUserCandidates()) {
        if (c.code == "thkb" && c.text == "我们") saved = true;
    }
    CHECK(saved);
    type_str(eng, "thkb");
    CHECK_STR_EQ(eng.candidates().front().text, "我们");
    CHECK(eng.candidates().front().type == CandidateType::User);
}

TEST_CASE(engine23_creating_backspace_undo_and_enter) {
    seed_engine23();
    Config cfg = make_cfg23();
    DictLocalImpl svc(std::make_unique<DictManager>(cfg), nullptr);
    FakeClient client;
    InputEngine eng(cfg, svc, client);

    type_str(eng, "fkoau");
    CHECK_STR_EQ(eng.candidates().front().text, "万历");  // 动态组合 fk+oau
    CHECK(eng.handle_key(slash()));                        // 强制造词
    CHECK(eng.handle_key(digit("1")));                     // 选「万」，剩余 oau
    CHECK_STR_EQ(eng.candidates().front().text, "历");
    CHECK_STR_EQ(client.last_view.original_string, "万oau");  // 组字区显示已选字+剩余码
    // 退格撤销最近选定的字
    CHECK(eng.handle_key(backspace()));
    CHECK_STR_EQ(eng.candidates().front().text, "万");  // 回到首段
    CHECK(eng.handle_key(digit("1")));                  // 重新选「万」
    // Enter：原码上屏并退出，不保存词条
    CHECK(eng.handle_key(enter()));
    CHECK_STR_EQ(client.last_insert, "fkoau");
    CHECK_STR_EQ(eng.original_string(), "");
    bool saved = false;
    for (const auto& c : svc.GetUserCandidates()) {
        if (c.code == "fkoau") saved = true;
    }
    CHECK(!saved);
}

TEST_CASE(engine23_fallback_creating_and_esc_hold) {
    seed_engine23();
    Config cfg = make_cfg23();
    DictLocalImpl svc(std::make_unique<DictManager>(cfg), nullptr);
    FakeClient client;
    InputEngine eng(cfg, svc, client);

    type_str(eng, "fkox");  // 无前缀命中、无法完整分段 → 自动进入造词回退态
    CHECK_STR_EQ(eng.candidates().front().text, "万");  // 段 fk 的字
    CHECK(eng.handle_key(esc()));                        // Esc 退出回普通输入
    CHECK(eng.candidates().front().type == CandidateType::Placeholder);
    CHECK_STR_EQ(eng.candidates().front().text, "fkox");
    // Esc 后编码未变：不自动重进造词（hold）
    CHECK(eng.candidates().front().type == CandidateType::Placeholder);
    // 编码变动后 hold 解除：仍无候选则重新进入回退造词
    CHECK(eng.handle_key(alpha("q")));
    CHECK_STR_EQ(eng.candidates().front().text, "万");
}

TEST_CASE(engine23_inactive_in_mixed_mode) {
    seed_engine23();
    Config cfg = make_cfg23();
    cfg.code_mode = CodeMode::WubiPinyin;  // 非纯五笔：功能不生效
    DictLocalImpl svc(std::make_unique<DictManager>(cfg), nullptr);
    FakeClient client;
    InputEngine eng(cfg, svc, client);

    type_str(eng, "dsdhghg");
    CHECK(eng.candidates().front().type == CandidateType::Placeholder);  // 无动态组词
    CHECK(eng.handle_key(slash()));  // / 落到标点处理
    CHECK_STR_EQ(client.last_insert, "、");
}

TEST_CASE(engine23_inactive_when_ding_mode) {
    seed_engine23();
    Config cfg = make_cfg23();
    cfg.wubi_ding_mode = WubiDingMode::Ding35;  // 顶字开启：功能不生效
    DictLocalImpl svc(std::make_unique<DictManager>(cfg), nullptr);
    FakeClient client;
    InputEngine eng(cfg, svc, client);

    type_str(eng, "dsdhghg");
    CHECK(eng.candidates().front().type == CandidateType::Placeholder);
}

TEST_CASE(engine23_slash_empty_buffer_is_punctuation) {
    seed_engine23();
    Config cfg = make_cfg23();
    DictLocalImpl svc(std::make_unique<DictManager>(cfg), nullptr);
    FakeClient client;
    InputEngine eng(cfg, svc, client);

    // 组字区为空：/ 仍是标点顿号
    CHECK(eng.handle_key(slash()));
    CHECK_STR_EQ(client.last_insert, "、");
}

TEST_CASE(engine23_combo_commit_auto_saves_user_word) {
    seed_engine23();
    Config cfg = make_cfg23();
    DictLocalImpl svc(std::make_unique<DictManager>(cfg), nullptr);
    FakeClient client;
    InputEngine eng(cfg, svc, client);

    type_str(eng, "dsdhghg");  // 码表无此词，动态组合出「山泉水」
    CHECK_STR_EQ(eng.candidates().front().text, "山泉水");
    CHECK(eng.handle_key(digit("1")));  // 数字上屏组合候选 = 隐式造词
    CHECK_STR_EQ(client.last_insert, "山泉水");
    bool saved = false;
    for (const auto& c : svc.GetUserCandidates()) {
        if (c.code == "dsdhghg" && c.text == "山泉水") saved = true;
    }
    CHECK(saved);
    // 再次输入：用户词置首
    type_str(eng, "dsdhghg");
    CHECK_STR_EQ(eng.candidates().front().text, "山泉水");
    CHECK(eng.candidates().front().type == CandidateType::User);
}

TEST_CASE(engine23_table_word_commit_no_user_word) {
    seed_engine23();
    Config cfg = make_cfg23();
    DictLocalImpl svc(std::make_unique<DictManager>(cfg), nullptr);
    FakeClient client;
    InputEngine eng(cfg, svc, client);

    type_str(eng, "thkb");  // 码表词「我们」（组合同文本被去重，不算组合候选）
    CHECK_STR_EQ(eng.candidates().front().text, "我们");
    CHECK(eng.handle_key(digit("1")));
    CHECK_STR_EQ(client.last_insert, "我们");
    // 码表已有词条：上屏不应产生重复的用户词
    for (const auto& c : svc.GetUserCandidates()) {
        CHECK(!(c.code == "thkb" && c.text == "我们"));
    }
}

TEST_CASE(engine23_creating_remaining3_prefers_3code_char) {
    seed_engine23();
    Config cfg = make_cfg23();
    DictLocalImpl svc(std::make_unique<DictManager>(cfg), nullptr);
    FakeClient client;
    InputEngine eng(cfg, svc, client);

    type_str(eng, "fkoau");
    CHECK(eng.handle_key(slash()));     // 强制造词
    CHECK(eng.handle_key(digit("1")));  // 选「万」(fk)，剩余 oau 恰为 3 码
    // 剩余 3 码时 3 码字（历=oau）优先于 2 码字（偶=oa）：空格能一次收尾
    CHECK_STR_EQ(eng.candidates().front().text, "历");
    bool has2code = false;
    for (const auto& c : eng.candidates()) {
        if (c.text == "偶") has2code = true;
    }
    CHECK(has2code);  // 2 码字仍保留，仅排在后面
    CHECK(eng.handle_key(space()));  // 空格选「历」→ 完成并上屏
    CHECK_STR_EQ(client.last_insert, "万历");
}
