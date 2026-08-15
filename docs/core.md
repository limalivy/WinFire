# 内核设计与实现（core/）

> 本文是 WinFire 跨平台内核（纯 C++17，不依赖 Windows / macOS API）的设计参考文档。
> 按需阅读——日常任务只需遵循 [AGENTS.md](../AGENTS.md) 的红线规则即可；
> 涉及内核状态机、词库、统计、按键处理的具体实现时再查本文。

## 1. macOS → 跨平台内核 模块映射

| macOS（Swift）                        | 内核（C++）                              | 说明 |
|---------------------------------------|------------------------------------------|------|
| `types.swift` 枚举/标点表             | `types.h/.cpp`                           | 枚举同构，标点表 `default_punctuation()` |
| `Candidate` / `CandidateType`         | `candidate.h/.cpp`                       | 值语义 + `operator==` |
| `Defaults.Keys` / `ThemeConfig`       | `config.h`                               | 内核只读，持久化由外层 JSON 负责 |
| `NSEvent`                             | `key_event.h/.cpp`（`KeyEvent`）         | 平台层把 VK_* 翻译为 `KeyEvent` |
| `IMKInputController.client()`         | `input_client.h`（`InputClient` 纯虚）    | TSF 层实现 |
| `PunctuationConversion.swift`         | `punctuation.h/.cpp`                      | 引号/方括号成对状态机 |
| `DictManager.swift`                   | `dict_manager.h/.cpp`                     | SQLite glob 前缀查询、精确单字查询、分页、LRU 缓存、动态调频、用户词库 |
| `FireInputController.swift` + `Fire.swift` | `input_engine.h/.cpp`（`InputEngine`）| 17 段 handler 链 + 顶字状态机 + 二三组词/造词状态机 + `getCandidates`/`toggleInputMode` |
| `Utils.shouldConcatWithWhitespace`    | `InputEngine::should_concat_with_whitespace` | 中英文间自动加空格 |
| `ModifierKeyUpChecker.swift`          | `KeyEvent.toggle_input_mode_request`      | 修饰键单击时序检测下沉到平台层 |
| `InputModeCache.swift`                | `input_mode_cache.h/.cpp`（`InputModeCache`） | 按应用输入模式 LRU 缓存（cap=100） |
| `Utils/Statistics.swift`              | `statistics.h/.cpp`（`Statistics`）       | 输入统计 SQLite（去 SQLCipher/异步，改同步写入） |
| `FireInputServer.swift`（per-app）    | `InputEngine::restore/save_input_mode_for_app` | 按应用恢复/保存输入模式 |
| `TableBuilder/main.cpp`               | `tablebuilder/main.cpp`                   | 词库构建 |

## 2. 关键设计

### 2.1 按键抽象 KeyEvent
- 可见字符统一走 `text`（UTF-8），功能键走 `SpecialKey`，修饰键位为布尔字段。
- 中英文切换的「修饰键单击」时序检测（原 `ModifierKeyUpChecker`）不在内核，
  由平台层完成后置位 `toggle_input_mode_request`，内核只据此调用 `toggle_input_mode()`。

### 2.2 handler 链（17 段，顺序即优先级）
hotkey -> capsLock -> flagChanged -> enMode -> predictor -> pageKey -> group23 ->
deleteKey -> wubi52Ding -> wubi53Ding -> wubi35Ding -> charKey -> numberKey -> escKey ->
enterKey -> spaceKey -> punctuation

每个 handler 返回 `std::optional<bool>`：有值表示已决定是否消费（true=消费，false=透传），
链终止；无值（`std::nullopt`）继续下一个 handler。`handle_key()` 用成员函数指针数组按序调用。

### 2.3 顶字状态机
- 35 顶：3 码后继续输入默认顶上屏首候选；3 码后按空格声明「继续输入第 4 码」
  （空格仅作占位状态，不插入编辑框），候选窗缓存区展示下划线占位 `abc_`。
- 52 顶：4 码时把候选优先展示为「前 2 码首候选 + 后 2 码首候选」的 2+2 组合。
- 53 顶：4 码时优先展示「前 3 码首候选 + 第 4 码首候选」的 3+1 组合。
- 组合候选上屏时按拆分后的词条分别做字频统计（`hanzi_frequency_parts`）。

### 2.4 二三组词（`enable_23_group_words`，纯五笔 + 顶字关闭时激活）

面向「每字 2/3 码」的形码方案（码长由用户码表保证，内核不校验），提供拼音式组词：

- **动态组词**：输入时把编码按 2/3 码 DFS 枚举全部可成立的分段（每段能精确查到单字，
  `DictManager::get_exact_code_chars`，非前缀），组合出词候选合并进第 1 页——
  词库结果（码表词 + 用户词）在前、组合在后，按文本去重；组合按「各段位次和」排序，
  数量上限 `candidate_count`，仅处理 ≤24 码输入。码表没有的词也能直接打出来
  （如 山 ds + 泉 dhg + 水 hg → `dsdhghg` 出「山泉水」）。**组合候选上屏即隐式造词**：
  以组合身份存活的候选（被码表/用户词去重的不算）一经上屏（空格/数字/鼠标/标点先上屏）
  自动存入用户词库，下次同码置顶——无需按 `/` 显式造词。上屏照常走动态调频记忆与
  `hanzi_frequency_parts` 拆分统计。
- **造词**（搜狗拼音式逐字选）：组字区 ≥2 码时按 `/` 手动进入；候选窗显示剩余编码
  「前 2 码 / 前 3 码」的精确单字（2 码在前；剩余恰为 3 码时 3 码字优先——
  此时选 2 码字会剩 1 个无法分段的死码），数字/空格选字，选完自动保存
  （`IDictService::SaveUserWord` → dictd 写 sqlite 用户词 + 全量同步 user-dict.txt）
  并整词上屏。退格撤销最近选字，Esc 放弃（编码保留），Enter 原码上屏。
- **自动进入（回退态）**：普通候选完全为空（词库与动态组词均未命中）时自动进入造词
  显示段候选；普通候选一出现即自动回落（手动 `/` 进入除外），不干扰连续拼词。
  Esc 后置 `group23_escape_hold_` 暂停自动进入，编码变动后解除。
- 组词模式下「唯一候选自动上屏」被禁用（4 码可能是词的中途）；35/52/53 顶字与反查、
  临时英文（`;` 开头）状态下不激活。造词中 Ctrl+数字置首被跳过（防把整段编码误写为单字用户词）。

### 2.5 词库 DictManager
- `wb_py_dict(id, wbcode, text, type, query)`，`query glob :queryLike` 前缀匹配（`PRAGMA case_sensitive_like=ON`）。
- 1-3 码首屏结果走 LRU 缓存（countLimit=5000，`list<pair> + map<iterator>` 实现，O(1) 提升/淘汰）。
- 内存 LRU 支持持久化快照：构造时从 `query_cache.bin` 加载上次会话积累，析构时全量写回（`SaveCacheStore`/`LoadCacheStore`）；批量变更（reinit/用户词导入）经 `clear_query_cache` 整体失效，单条造词/置首（`prepend_candidate`）经 `invalidate_cache_for_code` 只定向失效该码及其前缀，保住其余预热缓存。
- 每次 `clear_query_cache()` / `invalidate_cache_for_code()` 递增 `user_cache_generation_` 代次，供 dictd 纳入 CacheValidate token 计算，DLL 据此失效本地缓存。
- `query.count >= 4` 时应用动态调频（把记忆的首选提到第一位）。
- 反引号 + 拼音反查形码；`;` 前缀临时英文占位候选。

### 2.6 组字区显示
- `show_code_in_window` 开启时组字区只放一个占位空格，编码显示在候选窗；关闭时组字区直接展示输入码。

### 2.7 按应用输入模式（per-app）
- `InputModeCache`：LRU（cap=100），`app_id -> InputMode`；命中刷新访问顺序，超容量淘汰最久未用。
- `restore_input_mode_for_app`：先看 `app_settings` 固定设置（ZhHans/EnUS 直接切；RecentUsed 落缓存），
  再在 `keep_app_input_mode` 开启时读缓存；返回是否发生模式变化。
- `save_input_mode_for_app`：仅在 `keep_app_input_mode` 且该应用无固定设置时写缓存。
- 平台层（TSF）在焦点切换（`ITfThreadMgrEventSink::OnSetFocus`）时按宿主进程名做 save/restore。

### 2.8 输入统计 Statistics
- SQLite 库（`data` / `meta` / `hanzi_freq` / `word_freq` 表，`PRAGMA user_version` 迁移），同步写入。
- `record_candidate`：`enable_stats` 写打字量（`data`），`enable_hanzi` 写字词频（`word_freq`）；
  顶字组合按 `hanzi_frequency_parts` 拆分计数。
- 查询：累计字数、按日期区间、字词频列表（可按 app 聚合）、不同词条数、出现过的应用列表。
- 维护：清除全部 / 仅清字词频 / 导出 CSV（含 BOM，列「应用ID,词,次数」）。
- 引擎通过 `set_candidate_inserted_callback(CandidateInsertedInfo)` 把上屏事件回灌给统计。

> 词库查询的进程分离、IPC 协议与配置收敛设计见 [ipc.md](./ipc.md)。
