//
//  DictIpcProxy.h — IDictService 的 IPC 代理实现（转发到 fire_dictd.exe）
//
//  把 InputEngine 对查字/统计的调用编码为 IPC 请求，经命名管道发给后台进程。
//  - 同步方法（查询/PrependCandidate/GetUserCandidates）：等响应；失败/超时返回空
//    并置 available_=false（引擎降级透传）。
//  - 异步方法（调频/统计/Reinit）：fire-and-forget，只发帧。
//  - 构造时做一次 Hello 握手，取回后台就绪标志与 config 摘要（temp_en_trigger）。
//  详见 docs/dict-ipc-design.md §4.3 / §5。
//
#pragma once

#include <functional>
#include <list>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "fire/dict_service.h"
#include "NamedPipeClient.h"

namespace firewin {

class DictIpcProxy : public fire::IDictService {
public:
    // app_id：宿主进程名，握手时下发给后台。
    explicit DictIpcProxy(const std::string& app_id);
    ~DictIpcProxy() override = default;

    DictIpcProxy(const DictIpcProxy&) = delete;
    DictIpcProxy& operator=(const DictIpcProxy&) = delete;

    // 首次握手：连接后台并发 Hello。返回后台是否就绪（词库已打开）。
    // 失败（连不上/超时）时置 available_=false。
    bool Handshake();

    // 向 dictd 校验本地候选缓存是否仍有效（Activate / 配置变更 / 重连后调用）。
    // 据 dictd 返回的 token 决定清空/保留本地 LRU；据 allow_dll_cache 决定是否启用。
    // 通信失败时保守禁用缓存（清空 + 关闭），但不改动 available_（缓存有效性与
    // 后台可达性正交）。
    void ValidateCache() override;

    fire::QueryResult GetCandidates(const std::string& query, int page) override;
    fire::QueryResult GetReverseLookup(const std::string& pinyin, int page) override;
    fire::QueryResult GetExactCodeChars(const std::string& code, int page) override;
    bool SaveUserWord(const std::string& code, const std::string& text) override;
    void RememberDynamicFrequency(const std::string& query, const fire::Candidate& candidate) override;
    void SetCandidateToFirst(const std::string& query, const fire::Candidate& candidate) override;
    bool PrependCandidate(const fire::Candidate& candidate) override;
    std::vector<fire::Candidate> GetUserCandidates() override;
    void Reinit() override;
    void RecordCandidate(const fire::Candidate& candidate,
                         const std::string& app_id,
                         const std::vector<std::string>& hanzi_parts,
                         bool enable_stats,
                         bool enable_hanzi) override;
    void SaveCache(const std::string& app_id) override;
    bool IsAvailable() const override { return available_; }

    // 可用性恢复：当 available_ 失效（连接超时/握手失败）后，由按键热路径周期性
    // 调用，尝试重连并握手。带 1s 退避，避免每键都 CreateFile + 握手（每次握手有
    // 20ms 同步等待）。后台就绪后下一次按键即恢复中文输入。
    bool TryRecover() override;

    // 握手拿到的 config 摘要。
    char temp_en_trigger() const { return temp_en_trigger_; }

    // ---- config 收敛到 dictd ----
    // 设置 config 更新回调：ValidateCache 发现 dictd 的 config_token 与本地不一致时，
    // dictd 会回传全量 config_json；本代理据此调用该回调（TextService 在其中
    // ConfigStore::LoadFromString 原地填 config_，引擎经引用即见，不重建）。
    using ConfigUpdatedCallback = std::function<void(const std::string& config_json)>;
    void SetConfigUpdatedCallback(ConfigUpdatedCallback cb) { on_config_updated_ = std::move(cb); }
    // 供 TextService 在 bootstrap 后设已知 token（避免首次 ValidateCache 必拉全量）。
    void set_config_token(uint64_t t) { config_token_ = t; }

private:
    NamedPipeClient client_;
    std::string app_id_;
    bool available_ = false;
    char temp_en_trigger_ = ';';

    // config 版本指纹（dictd 算的 FNV-1a64(canonical json)）。0=未知，首次 ValidateCache
    // 必拉全量。ValidateCache 拿到 dictd 回传的非空 config_json 后更新此值。
    uint64_t config_token_ = 0;
    ConfigUpdatedCallback on_config_updated_;

    // 退避：记录上次尝试恢复的时刻，距上次不足 kRecoverBackoffMs 则跳过。
    ULONGLONG lastRecoverTick_ = 0;
    static constexpr DWORD kRecoverBackoffMs = 1000;

    // 同步 IPC 超时。实测（2026-08 日志）：52MB 码表冷页缓存下，未预热过的单码
    // 前缀首查（glob 前缀 + group by text 聚合排序）需 31~36ms，20ms 预算会误杀
    // 合法慢查询 → 读超时 → available_=false → 候选丢失，直到下一键 TryRecover
    // 才恢复（表现为「偶尔卡一下」）。放宽到 100ms 覆盖慢盘冷查询；dictd 真挂时
    // 最多阻塞一拍后走既有断线恢复路径，好于 20ms 误杀。
    static constexpr DWORD kSyncTimeoutMs = 100;

    // ---- DLL 本地候选缓存（三态模式，见 ValidateCache）----
    // dictd 在 CacheValidate 响应里裁决 allow_dll_cache；token 由 dictd 综合计算
    // （db mtime/size + ConfigDigest + user_cache_generation），变化即说明码表/配置/
    // 用户词变了，整个缓存失效（三态共用）。
    // - Off：未通过任何一次 ValidateCache（token=0/通信失败）——不缓存。
    // - SafeSubset：allow_dll_cache=false（如开启动态调频）。只缓存「构造上与
    //   动态调频无关」的结果：精确查字（get_exact_code_chars 只按 id 排序，不做
    //   调频重排）+ ≤3 码首屏前缀查询（调频重排仅对 ≥4 码生效）。二三组词每键
    //   数十次精确查字全靠此模式省 IPC 往返。
    // - Full：allow_dll_cache=true。全部缓存（含调频敏感的 ≥4 码前缀查询）。
    enum class DllCacheMode { Off, SafeSubset, Full };
    struct DllCacheKey {
        std::string query;
        int page = 1;
        bool operator==(const DllCacheKey& o) const {
            return page == o.page && query == o.query;
        }
    };
    struct DllCacheKeyHash {
        size_t operator()(const DllCacheKey& k) const noexcept {
            size_t h = std::hash<int>{}(k.page);
            h ^= std::hash<std::string>{}(k.query) + 0x9e3779b9 + (h << 6) + (h >> 2);
            return h;
        }
    };
    using DllCacheList = std::list<std::pair<DllCacheKey, fire::QueryResult>>;
    DllCacheList dll_cache_lru_;  // front=MRU，back=LRU
    std::unordered_map<DllCacheKey, DllCacheList::iterator, DllCacheKeyHash> dll_cache_map_;
    static constexpr size_t kDllCacheLimit = 1000;
    DllCacheMode dll_cache_mode_ = DllCacheMode::Off;  // 语义详见上方枚举注释
    uint64_t cache_token_ = 0;        // 上次 ValidateCache 拿到的 token（0=未校验/无效）

    bool dll_cache_get(const DllCacheKey& key, fire::QueryResult& out);
    void dll_cache_put(const DllCacheKey& key, const fire::QueryResult& result);
    void dll_cache_clear();
};

}  // namespace firewin
