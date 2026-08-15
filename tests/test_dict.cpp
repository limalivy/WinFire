//
//  词库查询测试，对应 DictManager.swift
//
#include <sstream>

#include "test_util.h"
#include "fire/dict_manager.h"

using namespace fire;

static std::string test_db_path() { return "test_dict.sqlite"; }

static void seed() {
    build_test_db(test_db_path(), {
        {"a", "工", "wb", "a"},
        {"aa", "式", "wb", "aa"},
        {"aaa", "工", "wb", "aaa"},
        {"aaaa", "工", "wb", "aaaa"},
        {"aaad", "工期", "wb", "aaad"},
        {"ss", "林", "wb", "ss"},
        {"ss", "林", "py", "lin"},
    });
}

TEST_CASE(dict_prefix_glob_query) {
    seed();
    Config cfg;
    cfg.db_path = test_db_path();
    cfg.code_mode = CodeMode::Wubi;
    cfg.candidate_count = 5;
    DictManager dm(cfg);
    auto r = dm.get_candidates("a", 1);
    // 前缀 a* 应命中多个
    CHECK(r.candidates.size() > 0);
    CHECK(r.candidates.front().type != CandidateType::Placeholder);
}

TEST_CASE(dict_no_match_placeholder) {
    seed();
    Config cfg;
    cfg.db_path = test_db_path();
    cfg.code_mode = CodeMode::Wubi;
    DictManager dm(cfg);
    auto r = dm.get_candidates("zzzz", 1);
    CHECK_EQ(r.candidates.size(), (size_t)1);
    CHECK(r.candidates.front().type == CandidateType::Placeholder);
}

TEST_CASE(dict_temp_en_trigger) {
    seed();
    Config cfg;
    cfg.db_path = test_db_path();
    DictManager dm(cfg);
    auto r = dm.get_candidates(";abc", 1);
    CHECK_EQ(r.candidates.size(), (size_t)1);
    CHECK(r.candidates.front().type == CandidateType::Placeholder);
    // 去掉首字符 ; 后为 abc
    CHECK_STR_EQ(r.candidates.front().text, "abc");
}

TEST_CASE(dict_reverse_lookup) {
    seed();
    Config cfg;
    cfg.db_path = test_db_path();
    cfg.candidate_count = 5;
    DictManager dm(cfg);
    auto r = dm.get_reverse_lookup_candidates("lin", 1);
    CHECK(r.candidates.size() >= 1);
    CHECK_STR_EQ(r.candidates.front().text, "林");
    // 展示形码 wbcode = ss
    CHECK_STR_EQ(r.candidates.front().code, "ss");
}

TEST_CASE(dict_pagination_has_next) {
    // 构建 7 条同前缀候选，candidateCount=5 => 第一页 hasNext
    build_test_db(test_db_path(), {
        {"b1", "甲", "wb", "b"},
        {"b2", "乙", "wb", "b"},
        {"b3", "丙", "wb", "b"},
        {"b4", "丁", "wb", "b"},
        {"b5", "戊", "wb", "b"},
        {"b6", "己", "wb", "b"},
        {"b7", "庚", "wb", "b"},
    });
    Config cfg;
    cfg.db_path = test_db_path();
    cfg.code_mode = CodeMode::Wubi;
    cfg.candidate_count = 5;
    DictManager dm(cfg);
    auto r = dm.get_candidates("b", 1);
    CHECK_EQ(r.candidates.size(), (size_t)5);
    CHECK(r.has_next);
    auto r2 = dm.get_candidates("b", 2);
    CHECK(r2.candidates.size() >= 1);
    CHECK(!r2.has_next);
}

// 简码：candidate.code 应为该 text 在当前查询前缀下最短的 wbcode。
// 五笔简码必为全码前缀（"工"=a/aa/aaa/aaaa），故字典序最小 = 最短 = 简码，
// min(wbcode) O(1) 聚合即可取到（与 macOS Fire 实现一致）。
TEST_CASE(dict_shortest_code_as_simple_code) {
    seed();
    Config cfg;
    cfg.db_path = test_db_path();
    cfg.code_mode = CodeMode::Wubi;
    cfg.candidate_count = 5;
    DictManager dm(cfg);
    // 查 "a"：query glob 'a*' 匹配 a/aa/aaa/aaaa，min(wbcode)="a" = 简码
    auto r = dm.get_candidates("a", 1);
    const Candidate* gong = nullptr;
    for (const auto& c : r.candidates) {
        if (c.text == "工") { gong = &c; break; }
    }
    CHECK(gong != nullptr);
    if (gong) CHECK_STR_EQ(gong->code, "a");
    // 查 "aaa"：query glob 'aaa*' 仅匹配 aaa/aaaa，min(wbcode)="aaa"
    // （"a" 不会被该查询命中，因 a 不以 aaa 为前缀）
    auto r2 = dm.get_candidates("aaa", 1);
    const Candidate* gong2 = nullptr;
    for (const auto& c : r2.candidates) {
        if (c.text == "工") { gong2 = &c; break; }
    }
    CHECK(gong2 != nullptr);
    if (gong2) CHECK_STR_EQ(gong2->code, "aaa");
}

// 回归 BUG3：写库后内存指纹必须刷新为 db 文件当前值，否则后续 SnapshotCacheStore
// 会把过期指纹写进快照、下次冷启动 LoadCacheStore 整体丢弃。
// 改库路径（prepend/update_user_dict 等）都经 clear_query_cache 收口，BUG3 修复在该
// 收口点调 refresh_db_fingerprint。这里验证 prepend 用户词后，快照指纹等于文件实际值。
//
// 设计说明：get_candidates 入口会 check_db_changed（mtime 变→reinit→refresh），它本身
// 也会刷新指纹，故 prepend 后再查一次会「间接刷新」，无法单独证伪「clear_query_cache
// 是否刷新」。本测试因此定位为「契约回归」：断言任意改库序列后快照指纹恒等于文件实际
// 值——任何一条刷新路径（ctor/reinit/clear_query_cache）被误删都会使其失败。
TEST_CASE(dict_prepend_refreshes_fingerprint) {
    seed();
    Config cfg;
    cfg.db_path = test_db_path();
    cfg.code_mode = CodeMode::Wubi;
    cfg.candidate_count = 5;
    DictManager dm(cfg);
    dm.SetCacheStorePath(test_db_path() + ".cache.bin");
    dm.get_candidates("a", 1);  // 填一条缓存，使快照非空

    // prepend 一条用户词：sqlite 写库，db 文件 mtime/size 改变。
    CHECK(dm.prepend_candidate(Candidate("aaaa", "测试词XYZ", CandidateType::User)));

    // prepend 清空了内存 LRU，重新查一次填回缓存（正常会话路径）。
    dm.get_candidates("a", 1);

    // 此刻快照指纹必须等于 prepend 后 db 文件的真实值（旧 bug：可能是 ctor 时刻值）。
    std::error_code ec;
    auto mtime_after = std::filesystem::last_write_time(test_db_path(), ec);
    int64_t expect_mtime = static_cast<int64_t>(mtime_after.time_since_epoch().count());
    int64_t expect_size = static_cast<int64_t>(std::filesystem::file_size(test_db_path(), ec));

    fire::CacheStoreSnapshot snap;
    bool has = dm.SnapshotCacheStore(snap);
    CHECK(has);
    CHECK_EQ(snap.db_size, expect_size);
    CHECK_EQ(snap.db_mtime, expect_mtime);

    std::remove((test_db_path() + ".cache.bin").c_str());
}

// ======================= 二三组词：精确单字查询 =======================

static void seed_exact() {
    build_test_db("test_dict_exact.sqlite", {
        {"th", "我", "wb", "th"},
        {"thk", "他", "wb", "thk"},   // th 的 3 码延伸单字（前缀但非精确 2 码）
        {"kb", "们", "wb", "kb"},
        {"thkb", "我们", "wb", "thkb"},  // 词：精确查询必须排除（length>1）
        {"dh", "泉", "wb", "dh"},
        {"dhg", "全", "wb", "dhg"},
        {"q1", "甲", "wb", "q1"},
        {"q2", "乙", "wb", "q2"},
        {"q3", "丙", "wb", "q3"},
        {"q4", "丁", "wb", "q4"},
        {"q5", "戊", "wb", "q5"},
        {"q6", "己", "wb", "q6"},
        {"q7", "庚", "wb", "q7"},
    });
}

TEST_CASE(dict_exact_code_chars_basic) {
    seed_exact();
    Config cfg;
    cfg.db_path = "test_dict_exact.sqlite";
    cfg.code_mode = CodeMode::Wubi;
    cfg.candidate_count = 5;
    DictManager dm(cfg);

    // 精确 2 码：只命中 query=th 的单字「我」，不含 3 码的「他」和词「我们」
    auto r2 = dm.get_exact_code_chars("th", 1);
    CHECK_EQ(r2.candidates.size(), (size_t)1);
    CHECK_STR_EQ(r2.candidates.front().text, "我");

    // 精确 3 码：只命中 query=thk 的「他」
    auto r3 = dm.get_exact_code_chars("thk", 1);
    CHECK_EQ(r3.candidates.size(), (size_t)1);
    CHECK_STR_EQ(r3.candidates.front().text, "他");

    // 无精确命中：空结果且不返回 Placeholder
    auto none = dm.get_exact_code_chars("zz", 1);
    CHECK_EQ(none.candidates.size(), (size_t)0);
    CHECK(!none.has_next);
}

TEST_CASE(dict_exact_code_chars_user_word_first) {
    seed_exact();
    Config cfg;
    cfg.db_path = "test_dict_exact.sqlite";
    cfg.code_mode = CodeMode::Wubi;
    cfg.candidate_count = 5;
    DictManager dm(cfg);

    // 同码多字：插入单字用户词后，用户词（负 id）排在码表字之前
    dm.prepend_candidate(Candidate("dh", "乙", CandidateType::User));
    auto r = dm.get_exact_code_chars("dh", 1);
    CHECK(r.candidates.size() >= 2);
    CHECK_STR_EQ(r.candidates.front().text, "乙");
    CHECK(r.candidates.front().type == CandidateType::User);
}

TEST_CASE(dict_exact_code_chars_pagination) {
    seed_exact();
    Config cfg;
    cfg.db_path = "test_dict_exact.sqlite";
    cfg.code_mode = CodeMode::Wubi;
    cfg.candidate_count = 5;
    DictManager dm(cfg);

    // 用 update_user_dict 造 7 个同码用户单字（词必须单字才命中精确查询）
    dm.update_user_dict("xx 甲 乙 丙 丁 戊 己 庚");
    auto p1 = dm.get_exact_code_chars("xx", 1);
    CHECK_EQ(p1.candidates.size(), (size_t)5);
    CHECK(p1.has_next);
    auto p2 = dm.get_exact_code_chars("xx", 2);
    CHECK_EQ(p2.candidates.size(), (size_t)2);
    CHECK(!p2.has_next);
}

// ======================= 精确单字内存表：等价性 + 同步 =======================

// SQL 参照实现：与 exact_statement_sql 同构（按 mode 取 type 过滤 + limit 分页），
// 供对拍验证内存表与直查 SQL 的候选三元组（wbcode/text/type）与 has_next 全等。
static QueryResult sql_reference_exact(const std::string& db_path, CodeMode mode,
                                       const std::string& code, int page, int count) {
    sqlite3* db = nullptr;
    sqlite3_open(db_path.c_str(), &db);
    std::string type_filter = (mode == CodeMode::Pinyin) ? "'py', 'user'" : "'wb', 'user'";
    std::ostringstream sql;
    sql << "select min(wbcode), text, type from wb_py_dict "
        << "where query = '" << code << "' and length(text) = 1 and type in (" << type_filter
        << ") group by text order by id limit " << (page - 1) * count << ", " << (count + 1);
    sqlite3_stmt* stmt = nullptr;
    QueryResult result;
    if (sqlite3_prepare_v2(db, sql.str().c_str(), -1, &stmt, nullptr) == SQLITE_OK) {
        while (sqlite3_step(stmt) == SQLITE_ROW) {
            const unsigned char* c0 = sqlite3_column_text(stmt, 0);
            const unsigned char* c1 = sqlite3_column_text(stmt, 1);
            const unsigned char* c2 = sqlite3_column_text(stmt, 2);
            CandidateType type = CandidateType::Wb;
            candidate_type_from_string(c2 ? (const char*)c2 : "", type);
            result.candidates.emplace_back(c0 ? (const char*)c0 : "", c1 ? (const char*)c1 : "",
                                           type);
        }
    }
    sqlite3_finalize(stmt);
    sqlite3_close(db);
    if (result.candidates.size() > (size_t)count) {
        result.has_next = true;
        result.candidates.resize(count);
    }
    return result;
}

static void check_exact_equal(const QueryResult& got, const QueryResult& want,
                              const char* label) {
    CHECK_EQ(got.has_next, want.has_next);
    CHECK_EQ(got.candidates.size(), want.candidates.size());
    for (size_t i = 0; i < got.candidates.size() && i < want.candidates.size(); ++i) {
        if (got.candidates[i].code != want.candidates[i].code ||
            got.candidates[i].text != want.candidates[i].text ||
            got.candidates[i].type != want.candidates[i].type) {
            std::printf("  [FAIL] %s: candidate[%zu] got (%s,%s,%d) want (%s,%s,%d)\n", label,
                        i, got.candidates[i].code.c_str(), got.candidates[i].text.c_str(),
                        (int)got.candidates[i].type, want.candidates[i].code.c_str(),
                        want.candidates[i].text.c_str(), (int)want.candidates[i].type);
            testfx::failures()++;
        }
    }
}

static void seed_table_equiv() {
    build_test_db("test_dict_table.sqlite", {
        // 同码多字（跨页）：th 码 6 个 wb 单字
        {"th", "我", "wb", "th"},
        {"th", "握", "wb", "th"},
        {"th", "卧", "wb", "th"},
        {"th", "沃", "wb", "th"},
        {"th", "蜗", "wb", "th"},
        {"th", "哦", "wb", "th"},
        {"thk", "他", "wb", "thk"},      // 3 码延伸字：不进 th 精确结果
        {"thkb", "我们", "wb", "thkb"},  // 词：精确查询必须排除
        // py 侧
        {"xi", "西", "py", "xi"},
        {"xihu", "西湖", "py", "xihu"},  // py 词：排除
        // 同字同 query 跨 wb/py：两张表各自折叠
        {"ss", "林", "wb", "ss"},
        {"ssu", "林", "py", "ss"},
        // argmin 折叠边角：tt 码 py 侧两行同字不同 wbcode（bb 后插入 aa<bb，
        // 组代表 = aa 行、组序按该行 id），另有更晚插入的参照字
        {"bb", "同", "py", "tt"},
        {"aa", "同", "py", "tt"},
        {"zz9", "志", "py", "tt"},
        {"tt", "题", "wb", "tt"},
    });
}

TEST_CASE(dict_exact_table_sql_equivalence) {
    seed_table_equiv();
    Config cfg;
    cfg.db_path = "test_dict_table.sqlite";
    cfg.candidate_count = 4;
    cfg.code_mode = CodeMode::Wubi;
    DictManager dm(cfg);
    dm.ensure_exact_char_tables();  // 显式建表（查询路径也会懒构建）

    const char* wb_codes[] = {"th", "thk", "thkb", "ss", "tt", "xi", "zz"};
    for (const char* code : wb_codes) {
        for (int page = 1; page <= 3; ++page) {
            check_exact_equal(dm.get_exact_code_chars(code, page),
                              sql_reference_exact(cfg.db_path, CodeMode::Wubi, code, page,
                                                  cfg.candidate_count),
                              (std::string("wb ") + code + " p" + std::to_string(page)).c_str());
        }
    }

    cfg.code_mode = CodeMode::Pinyin;  // 切拼音模式：读 py 表
    const char* py_codes[] = {"xi", "xihu", "ss", "tt"};
    for (const char* code : py_codes) {
        for (int page = 1; page <= 3; ++page) {
            check_exact_equal(dm.get_exact_code_chars(code, page),
                              sql_reference_exact(cfg.db_path, CodeMode::Pinyin, code, page,
                                                  cfg.candidate_count),
                              (std::string("py ") + code + " p" + std::to_string(page)).c_str());
        }
    }
}

TEST_CASE(dict_exact_table_sync_on_prepend) {
    seed_table_equiv();
    Config cfg;
    cfg.db_path = "test_dict_table.sqlite";
    cfg.code_mode = CodeMode::Wubi;
    cfg.candidate_count = 4;
    DictManager dm(cfg);
    dm.get_exact_code_chars("th", 1);  // 触发建表（此后表为干净态）

    // 单条置首/造词（负 id）：同步路径生效，用户字排最前
    dm.prepend_candidate(Candidate("th", "沃", CandidateType::User));
    auto r = dm.get_exact_code_chars("th", 1);
    CHECK_EQ(r.candidates.size(), (size_t)4);
    CHECK_STR_EQ(r.candidates.front().text, "沃");
    CHECK(r.candidates.front().type == CandidateType::User);
    // 同码其余字保持且去重（原 wb 行的「沃」被用户行取代，仍只出现一次）
    int wo_count = 0;
    for (int page = 1; page <= 3; ++page) {
        for (const auto& c : dm.get_exact_code_chars("th", page).candidates) {
            if (c.text == "沃") ++wo_count;
        }
    }
    CHECK_EQ(wo_count, 1);
    // 与 SQL 对拍：同步后全页等价
    for (int page = 1; page <= 3; ++page) {
        check_exact_equal(dm.get_exact_code_chars("th", page),
                          sql_reference_exact(cfg.db_path, CodeMode::Wubi, "th", page,
                                              cfg.candidate_count),
                          "wb th after prepend");
    }
    // 未受影响的其它码不漂移
    check_exact_equal(dm.get_exact_code_chars("ss", 1),
                      sql_reference_exact(cfg.db_path, CodeMode::Wubi, "ss", 1,
                                          cfg.candidate_count),
                      "wb ss untouched");
}

TEST_CASE(dict_exact_table_word_prepend_no_effect) {
    seed_table_equiv();
    Config cfg;
    cfg.db_path = "test_dict_table.sqlite";
    cfg.code_mode = CodeMode::Wubi;
    cfg.candidate_count = 4;
    DictManager dm(cfg);
    dm.get_exact_code_chars("th", 1);  // 建表

    // 造「词」：精确单字结果不受影响（thkb 本就无单字条目）
    dm.prepend_candidate(Candidate("thkb", "我们", CandidateType::User));
    check_exact_equal(dm.get_exact_code_chars("thkb", 1),
                      sql_reference_exact(cfg.db_path, CodeMode::Wubi, "thkb", 1,
                                          cfg.candidate_count),
                      "wb thkb word prepend");
}

TEST_CASE(dict_exact_table_rebuild_on_user_dict_update) {
    seed_table_equiv();
    Config cfg;
    cfg.db_path = "test_dict_table.sqlite";
    cfg.code_mode = CodeMode::Wubi;
    cfg.candidate_count = 4;
    DictManager dm(cfg);
    dm.prepend_candidate(Candidate("dh", "乙", CandidateType::User));
    auto with_user = dm.get_exact_code_chars("dh", 1);
    CHECK_STR_EQ(with_user.candidates.front().text, "乙");

    // 用户词全量替换（清空）：置脏重建，用户字消失
    dm.update_user_dict("");
    auto cleared = dm.get_exact_code_chars("dh", 1);
    CHECK_EQ(cleared.candidates.size(), (size_t)0);
    check_exact_equal(dm.get_exact_code_chars("th", 1),
                      sql_reference_exact(cfg.db_path, CodeMode::Wubi, "th", 1,
                                          cfg.candidate_count),
                      "wb th after user dict update");
}
