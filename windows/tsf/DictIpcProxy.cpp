//
//  DictIpcProxy.cpp
//
#include "DictIpcProxy.h"
#include "DebugLog.h"

namespace firewin {

using namespace fire::ipc;

DictIpcProxy::DictIpcProxy(const std::string& app_id) : app_id_(app_id) {}

bool DictIpcProxy::Handshake() {
    HelloRequest req;
    req.client_version = kProtocolVersion;
    req.app_id = app_id_;

    ULONGLONG t0 = GetTickCount64();
    MsgType respType;
    std::vector<uint8_t> respPayload;
    if (!client_.SendRequest(MsgType::Hello, encode_hello_request(req), respType, respPayload,
                             kSyncTimeoutMs)) {
        available_ = false;
        FIRE_LOG(L"[WinFire] Handshake: FAIL (send/timeout), available_=false took=%lums\n",
                 (unsigned long)(GetTickCount64() - t0));
        return false;  // 连不上后台
    }
    if (respType != MsgType::Hello) {
        available_ = false;
        FIRE_LOG(L"[WinFire] Handshake: FAIL (resp type=%u != Hello)\n", (unsigned)respType);
        return false;
    }
    Reader r(respPayload);
    HelloResponse resp = decode_hello_response(r);
    if (!r.ok()) {
        available_ = false;
        FIRE_LOG(L"[WinFire] Handshake: FAIL (decode error)\n");
        return false;
    }
    temp_en_trigger_ = resp.temp_en_trigger;
    bool wasAvail = available_;
    available_ = resp.ready;
    FIRE_LOG(L"[WinFire] Handshake: OK server_ready=%d available_=%d->%d took=%lums\n",
             resp.ready ? 1 : 0, wasAvail ? 1 : 0, available_ ? 1 : 0,
             (unsigned long)(GetTickCount64() - t0));
    // 已成功握手（连上后台并拿到响应）；available_ 反映后台是否就绪。
    return true;
}

bool DictIpcProxy::TryRecover() {
    if (available_) return true;
    // 退避：避免每键都尝试重连（每次握手需 20ms 同步等待）。后台启动通常在数百 ms 内。
    ULONGLONG now = GetTickCount64();
    if (lastRecoverTick_ != 0 && now - lastRecoverTick_ < kRecoverBackoffMs) {
        FIRE_LOG(L"[WinFire] TryRecover: throttled (last try %lums ago, backoff=%lums)\n",
                 (unsigned long)(now - lastRecoverTick_), (unsigned long)kRecoverBackoffMs);
        return false;  // 距上次尝试太近，跳过
    }
    lastRecoverTick_ = now;
    FIRE_LOG(L"[WinFire] TryRecover: attempting Handshake (available was false)\n");
    // EnsureConnected 已在 Handshake 内调用，此处直接重新握手（会重连 + 拉后台）。
    if (!Handshake()) return false;
    // 重连成功后必须重新校验缓存：token 可能因后台重启而变化（dictd 重启 = 新 generation）。
    ValidateCache();
    return true;
}

void DictIpcProxy::ValidateCache() {
    CacheValidateRequest req;
    req.client_version = kProtocolVersion;
    req.app_id = app_id_;
    req.client_config_token = config_token_;  // dictd 比对，不一致则回传全量 config_json

    MsgType respType;
    std::vector<uint8_t> respPayload;
    if (!client_.SendRequest(MsgType::CacheValidate, encode_cache_validate_request(req),
                             respType, respPayload, kSyncTimeoutMs)) {
        // 通信失败：保守禁用缓存（清空 + 关闭），不动 available_（缓存有效性与
        // 后台可达性正交；available_ 由 GetCandidates 等热路径单独维护）。
        bool wasEnabled = dll_cache_mode_ != DllCacheMode::Off;
        dll_cache_clear();
        dll_cache_mode_ = DllCacheMode::Off;
        if (wasEnabled) {
            FIRE_LOG(L"[WinFire] ValidateCache: FAIL (send/timeout), dll_cache disabled\n");
        }
        return;
    }
    if (respType != MsgType::CacheValidate) {
        dll_cache_clear();
        dll_cache_mode_ = DllCacheMode::Off;
        FIRE_LOG(L"[WinFire] ValidateCache: FAIL (resp type=%u != CacheValidate)\n",
                 (unsigned)respType);
        return;
    }
    Reader r(respPayload);
    CacheValidateResponse resp = decode_cache_validate_response(r);
    if (!r.ok()) {
        dll_cache_clear();
        dll_cache_mode_ = DllCacheMode::Off;
        FIRE_LOG(L"[WinFire] ValidateCache: FAIL (decode error)\n");
        return;
    }
    // 候选缓存 token 变化 → 码表/配置/用户词变了，整个缓存失效。
    if (resp.token != cache_token_) {
        dll_cache_clear();
        FIRE_LOG(L"[WinFire] ValidateCache: token changed (old=%llu new=%llu), cache cleared\n",
                 (unsigned long long)cache_token_, (unsigned long long)resp.token);
        cache_token_ = resp.token;
    }
    // 模式裁决：dictd 未就绪（token=0）→ Off；allow_dll_cache=false（如开启动态
    // 调频）→ SafeSubset（只缓存构造上与调频无关的子集，准入见各查询方法）；
    // 否则 Full。Full→SafeSubset 时已缓存的调频敏感条目（≥4 码前缀）不再可用，
    // 整体清空重建；SafeSubset→Full 安全子集仍有效，保留不清。
    DllCacheMode new_mode = (resp.token == 0)   ? DllCacheMode::Off
                            : resp.allow_dll_cache ? DllCacheMode::Full
                                                   : DllCacheMode::SafeSubset;
    if (new_mode == DllCacheMode::SafeSubset && dll_cache_mode_ == DllCacheMode::Full) {
        dll_cache_clear();
    }
    dll_cache_mode_ = new_mode;
    // config 部分：token 变化时 dictd 回传全量 config_json，交给回调原地填 config_。
    // 不变则 config_json 为空，跳过（省一次序列化）。
    // 线程约束：本回调在调用 ValidateCache 的线程上执行（当前始终是 TSF 主线程，
    // SendRequest 是同步 IPC）。config_ 同时被 InputEngine 读取（同线程），无数据竞争。
    // 若将来从其他线程调用 ValidateCache，需先把 config_ 改为线程安全访问。
    if (!resp.config_json.empty() && on_config_updated_) {
        on_config_updated_(resp.config_json);
        FIRE_LOG(L"[WinFire] ValidateCache: config updated (token %llu -> %llu)\n",
                 (unsigned long long)config_token_, (unsigned long long)resp.config_token);
    }
    config_token_ = resp.config_token;
    FIRE_LOG(L"[WinFire] ValidateCache: OK token=%llu allow_dll_cache=%d mode=%d cfg_token=%llu\n",
             (unsigned long long)resp.token, resp.allow_dll_cache ? 1 : 0,
             static_cast<int>(dll_cache_mode_), (unsigned long long)resp.config_token);
}

fire::QueryResult DictIpcProxy::GetCandidates(const std::string& query, int page) {
#ifdef FIRE_DEBUG
    const double t0 = FirePerfMs();  // 耗时统计基准（仅 Debug，Release 零开销）
#endif
    // 本地 LRU 命中：直接返回，0 次 IPC 往返。
    // Full：全部可缓存；SafeSubset（如开启动态调频）：仅「≤3 码首屏」——调频
    // 重排只对 ≥4 码查询生效（should_apply_dynamic_frequency），≤3 码顺序与调频
    // 记忆无关，缓存不会陈旧。编码为纯 ASCII，字节长度即码长。
    bool cacheable = dll_cache_mode_ == DllCacheMode::Full ||
                     (dll_cache_mode_ == DllCacheMode::SafeSubset && page == 1 &&
                      query.size() <= 3);
    if (cacheable) {
        DllCacheKey key{query, page};
        fire::QueryResult cached;
        if (dll_cache_get(key, cached)) {
            FIRE_LOG(L"[WinFire] GetCandidates: HIT cache q='%hs' page=%d took=%.3fms results=%zu\n",
                     query.c_str(), page, FirePerfMs() - t0, cached.candidates.size());
            return cached;
        }
    }

    QueryRequest req;
    req.query = query;
    req.page = page;
    MsgType respType;
    std::vector<uint8_t> respPayload;
    if (!client_.SendRequest(MsgType::QueryCandidates, encode_query_request(req), respType,
                             respPayload, kSyncTimeoutMs)) {
        bool wasAvail = available_;
        available_ = false;
        FIRE_LOG(L"[WinFire] GetCandidates: FAIL q='%hs' available_=%d->false took=%.3fms\n",
                 query.c_str(), wasAvail ? 1 : 0, FirePerfMs() - t0);
        return {};
    }
    bool wasAvail = available_;
    available_ = true;
    Reader r(respPayload);
    fire::QueryResult result = (respType == MsgType::QueryCandidates) ? decode_query_result(r) : fire::QueryResult{};
    if (!wasAvail) {
        FIRE_LOG(L"[WinFire] GetCandidates: RECOVERED available_ false->true, q='%hs' results=%zu\n",
                 query.c_str(), result.candidates.size());
    }
    FIRE_LOG(L"[WinFire] GetCandidates: MISS cache q='%hs' page=%d took=%.3fms results=%zu\n",
             query.c_str(), page, FirePerfMs() - t0, result.candidates.size());
    // IPC 成功且缓存准入：填入本地 LRU 供下次命中。
    if (cacheable && respType == MsgType::QueryCandidates) {
        dll_cache_put(DllCacheKey{query, page}, result);
    }
    return result;
}

fire::QueryResult DictIpcProxy::GetReverseLookup(const std::string& pinyin, int page) {
    QueryRequest req;
    req.query = pinyin;
    req.page = page;
    MsgType respType;
    std::vector<uint8_t> respPayload;
    if (!client_.SendRequest(MsgType::ReverseLookup, encode_query_request(req), respType,
                             respPayload, kSyncTimeoutMs)) {
        available_ = false;
        return {};
    }
    available_ = true;
    if (respType != MsgType::ReverseLookup) return {};
    Reader r(respPayload);
    return decode_query_result(r);
}

fire::QueryResult DictIpcProxy::GetExactCodeChars(const std::string& code, int page) {
#ifdef FIRE_DEBUG
    const double t0 = FirePerfMs();  // 二三组词热路径：每键最多数十次精确查询
#endif
    // 本地 LRU：query 加 "e|" 前缀与前缀查询区分（同串两种语义）。
    // 二三组词每键会对多个 2/3 码子串做精确查询，命中缓存可省大量 IPC 往返。
    // 精确查字结果只按 id 排序、不做调频重排，构造上与动态调频无关，
    // SafeSubset（调频开）下也可缓存。
    bool cacheable = dll_cache_mode_ != DllCacheMode::Off;
    std::string cache_query = "e|" + code;
    if (cacheable) {
        DllCacheKey key{cache_query, page};
        fire::QueryResult cached;
        if (dll_cache_get(key, cached)) {
            FIRE_LOG(L"[WinFire] GetExactCodeChars: HIT cache q='%hs' results=%zu took=%.3fms\n",
                     code.c_str(), cached.candidates.size(), FirePerfMs() - t0);
            return cached;
        }
    }
    QueryRequest req;
    req.query = code;
    req.page = page;
    MsgType respType;
    std::vector<uint8_t> respPayload;
    if (!client_.SendRequest(MsgType::ExactCodeQuery, encode_query_request(req), respType,
                             respPayload, kSyncTimeoutMs)) {
        available_ = false;
        FIRE_LOG(L"[WinFire] GetExactCodeChars: FAIL q='%hs' took=%.3fms (timeout=%lums)\n",
                 code.c_str(), FirePerfMs() - t0, (unsigned long)kSyncTimeoutMs);
        return {};
    }
    available_ = true;
    if (respType != MsgType::ExactCodeQuery) return {};
    Reader r(respPayload);
    fire::QueryResult result = decode_query_result(r);
    FIRE_LOG(L"[WinFire] GetExactCodeChars: MISS cache q='%hs' results=%zu took=%.3fms\n",
             code.c_str(), result.candidates.size(), FirePerfMs() - t0);
    if (cacheable) {
        dll_cache_put(DllCacheKey{cache_query, page}, result);
    }
    return result;
}

bool DictIpcProxy::SaveUserWord(const std::string& code, const std::string& text) {
    // 二三组词造词完成：dictd 写 sqlite 用户词并同步 user-dict.txt。
    // 必须 fire-and-forget：dictd 侧要做两次无索引全表扫描（type='user'）+
    // sqlite INSERT + user-dict.txt 重写，同步 20ms 超时极易超时——一旦超时
    // Disconnect + available_=false，在记事本等 OnTestKeyDown 宿主里表现为
    // 造词后"卡字"（只剩英文直通）。引擎本就忽略返回值（失败不阻断上屏），
    // 无需等响应；同连接 FIFO 保证 dictd 先落库再处理后续查询帧。
    AddUserWordRequest req;
    req.code = code;
    req.text = text;
#ifdef FIRE_DEBUG
    const double t0 = FirePerfMs();  // SendAsync 写帧在管道满时可阻塞至 20ms 超时
#endif
    bool queued = client_.SendAsync(MsgType::AddUserWord, encode_add_user_word_request(req));
    FIRE_LOG(L"[WinFire] SaveUserWord: code='%hs' queued=%d send=%.3fms\n",
             code.c_str(), queued ? 1 : 0, FirePerfMs() - t0);
    return queued;
}

void DictIpcProxy::RememberDynamicFrequency(const std::string& query,
                                            const fire::Candidate& candidate) {
    FreqRequest req;
    req.query = query;
    req.candidate = candidate;
#ifdef FIRE_DEBUG
    const double t0 = FirePerfMs();  // 每次上屏必发；管道满时写帧可阻塞
#endif
    client_.SendAsync(MsgType::RememberFreq, encode_freq_request(req));
    FIRE_LOG(L"[WinFire] RememberDynamicFrequency: q='%hs' send=%.3fms\n",
             query.c_str(), FirePerfMs() - t0);
}

void DictIpcProxy::SetCandidateToFirst(const std::string& query, const fire::Candidate& candidate) {
    FreqRequest req;
    req.query = query;
    req.candidate = candidate;
    client_.SendAsync(MsgType::SetCandidateFirst, encode_freq_request(req));
}

bool DictIpcProxy::PrependCandidate(const fire::Candidate& candidate) {
    MsgType respType;
    std::vector<uint8_t> respPayload;
    if (!client_.SendRequest(MsgType::PrependCandidate, encode_candidate(candidate), respType,
                             respPayload, kSyncTimeoutMs)) {
        available_ = false;
        return false;
    }
    available_ = true;
    if (respType != MsgType::PrependCandidate) return false;
    Reader r(respPayload);
    return decode_bool(r);
}

std::vector<fire::Candidate> DictIpcProxy::GetUserCandidates() {
    MsgType respType;
    std::vector<uint8_t> respPayload;
    if (!client_.SendRequest(MsgType::GetUserCandidates, {}, respType, respPayload,
                             kSyncTimeoutMs)) {
        available_ = false;
        return {};
    }
    available_ = true;
    if (respType != MsgType::GetUserCandidates) return {};
    Reader r(respPayload);
    return decode_candidate_list(r);
}

void DictIpcProxy::Reinit() {
    client_.SendAsync(MsgType::Reinit, {});
}

void DictIpcProxy::RecordCandidate(const fire::Candidate& candidate, const std::string& app_id,
                                   const std::vector<std::string>& hanzi_parts, bool enable_stats,
                                   bool enable_hanzi) {
    RecordStatRequest req;
    req.candidate = candidate;
    req.app_id = app_id;
    req.hanzi_parts = hanzi_parts;
    req.enable_stats = enable_stats;
    req.enable_hanzi = enable_hanzi;
#ifdef FIRE_DEBUG
    const double t0 = FirePerfMs();  // 每次上屏必发；管道满时写帧可阻塞
#endif
    client_.SendAsync(MsgType::RecordStat, encode_record_stat(req));
    FIRE_LOG(L"[WinFire] RecordCandidate: send=%.3fms\n", FirePerfMs() - t0);
}

void DictIpcProxy::SaveCache(const std::string& app_id) {
    // Deactivate 时触发：fire-and-forget，不等回复。daemon 收到后带 1 分钟节流 +
    // 子线程落盘。即使这次没真存（daemon 不可用/被强杀），DLL 不在乎——不保证成功。
    SaveCacheRequest req;
    req.app_id = app_id;
    client_.SendAsync(MsgType::SaveCache, encode_save_cache_request(req));
}

// ---- DLL 本地候选 LRU（O(1) 提升/淘汰，与 DictManager 内存 LRU 同模式）----
bool DictIpcProxy::dll_cache_get(const DllCacheKey& key, fire::QueryResult& out) {
    auto it = dll_cache_map_.find(key);
    if (it == dll_cache_map_.end()) return false;
    out = it->second->second;
    // 提升到 front（splice O(1)）。
    dll_cache_lru_.splice(dll_cache_lru_.begin(), dll_cache_lru_, it->second);
    return true;
}

void DictIpcProxy::dll_cache_put(const DllCacheKey& key, const fire::QueryResult& result) {
    auto it = dll_cache_map_.find(key);
    if (it != dll_cache_map_.end()) {
        it->second->second = result;
        dll_cache_lru_.splice(dll_cache_lru_.begin(), dll_cache_lru_, it->second);
        return;
    }
    if (dll_cache_map_.size() >= kDllCacheLimit && !dll_cache_lru_.empty()) {
        auto victim = std::prev(dll_cache_lru_.end());
        dll_cache_map_.erase(victim->first);
        dll_cache_lru_.pop_back();
    }
    dll_cache_lru_.push_front({key, result});
    dll_cache_map_[key] = dll_cache_lru_.begin();
}

void DictIpcProxy::dll_cache_clear() {
    dll_cache_map_.clear();
    dll_cache_lru_.clear();
}

}  // namespace firewin
