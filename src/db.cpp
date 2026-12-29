#include "db.hpp"
#include <mysql/mysql.h>
#include <sys/random.h>
#include <crypt.h>
#include <openssl/crypto.h>
#include <cmath>
#include <charconv>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <cstdlib>
#include <fstream>
#include <filesystem>
#include <memory>
#include <mutex>
#include <condition_variable>
#include <vector>
#include <iostream>
#include <stdexcept>
#include <algorithm>
#include <type_traits>

using namespace std;

namespace {
using MysqlBool = std::remove_pointer_t<decltype(MYSQL_BIND::is_null)>;

void cleanse_string(string& s) {
    if (!s.empty()) OPENSSL_cleanse(s.data(), s.size());
    s.clear();
}

int env_int_clamped(const char* name, int fallback, int lo, int hi) {
    const char* raw = getenv(name);
    if (!raw || !*raw) return fallback;
    int val = fallback;
    auto r = from_chars(raw, raw + strlen(raw), val);
    if (r.ec != errc{} || r.ptr != raw + strlen(raw)) return fallback;
    return clamp(val, lo, hi);
}

MYSQL* open_mysql_conn() {
    const char* pass = getenv("FACE_PASS");
    const char* sock = getenv("FACE_SOCKET");
    const char* user = getenv("FACE_USER");
    const char* db = getenv("FACE_DB");
    if (!pass || !sock || !user || !db)
        throw runtime_error("start MySQL and source scripts/env.sh first");
    MYSQL* c = mysql_init(nullptr);
    if (!c) throw runtime_error("database operation failed");
    unsigned seconds = 5;
    mysql_options(c, MYSQL_OPT_CONNECT_TIMEOUT, &seconds);
    mysql_options(c, MYSQL_OPT_READ_TIMEOUT, &seconds);
    mysql_options(c, MYSQL_OPT_WRITE_TIMEOUT, &seconds);
    if (!mysql_real_connect(c, "localhost", user, pass, db, 0, sock, 0)) {
        cerr << "mysql connect error " << mysql_errno(c) << endl;
        mysql_close(c);
        throw runtime_error("database operation failed");
    }
    if (mysql_query(c, "SET SESSION innodb_lock_wait_timeout=4")) {
        cerr << "mysql init error " << mysql_errno(c) << endl;
        mysql_close(c);
        throw runtime_error("database operation failed");
    }
    return c;
}

class DbPool {
    mutex mu;
    condition_variable cv;
    vector<MYSQL*> idle;
    size_t max_conns = 8;
    size_t active = 0;
    bool closed = false;
    bool configured = false;

public:
    MYSQL* acquire() {
        MYSQL* conn = nullptr;
        {
            unique_lock<mutex> lk(mu);
            if (!configured) {
                max_conns = static_cast<size_t>(env_int_clamped("FACE_DB_POOL_SIZE", 8, 1, 32));
                configured = true;
            }
            cv.wait(lk, [&] { return closed || !idle.empty() || active < max_conns; });
            if (closed) throw runtime_error("database operation failed");
            if (!idle.empty()) {
                conn = idle.back();
                idle.pop_back();
            }
            ++active;
        }
        try {
            if (!conn) {
                conn = open_mysql_conn();
            } else if (mysql_ping(conn) != 0) {
                mysql_close(conn);
                conn = open_mysql_conn();
            }
            return conn;
        } catch (...) {
            lock_guard<mutex> lk(mu);
            --active;
            cv.notify_one();
            throw;
        }
    }

    void release(MYSQL* conn, bool healthy) {
        if (conn && healthy) {
            // Ensure no stray uncommitted transaction leaks into next borrower.
            if (mysql_rollback(conn) != 0 || mysql_autocommit(conn, true) != 0) {
                healthy = false;
            }
        }
        bool should_close = !healthy;
        {
            lock_guard<mutex> lk(mu);
            --active;
            if (!closed && healthy && idle.size() < max_conns) {
                idle.push_back(conn);
                should_close = false;
            } else {
                should_close = true;
            }
        }
        if (should_close && conn) mysql_close(conn);
        cv.notify_one();
    }

    void shutdown() {
        vector<MYSQL*> to_close;
        {
            lock_guard<mutex> lk(mu);
            closed = true;
            to_close.swap(idle);
        }
        cv.notify_all();
        for (MYSQL* c : to_close) {
            if (c) mysql_close(c);
        }
    }
};

DbPool& pool() {
    static DbPool instance;
    return instance;
}

struct PooledDb {
    MYSQL* c = nullptr;
    bool healthy = true;

    PooledDb() : c(pool().acquire()) {}
    PooledDb(const PooledDb&) = delete;
    PooledDb& operator=(const PooledDb&) = delete;
    ~PooledDb() {
        if (c) pool().release(c, healthy);
    }

    void exec_simple(const char* sql) {
        if (mysql_query(c, sql)) {
            unsigned err = mysql_errno(c);
            if (err >= 2000) healthy = false;
            cerr << "mysql error " << err << endl;
            throw runtime_error("database operation failed");
        }
    }
};

struct Stmt {
    MYSQL* conn;
    MYSQL_STMT* s;
    bool* healthy_flag;

    Stmt(PooledDb& db, const char* sql)
        : conn(db.c), s(mysql_stmt_init(db.c)), healthy_flag(&db.healthy) {
        if (!s) throw runtime_error("database operation failed");
        if (mysql_stmt_prepare(s, sql, static_cast<unsigned long>(strlen(sql))) != 0) {
            fail();
        }
    }
    Stmt(const Stmt&) = delete;
    Stmt& operator=(const Stmt&) = delete;
    ~Stmt() {
        if (s) mysql_stmt_close(s);
    }

    [[noreturn]] void fail(bool creating = false) {
        unsigned err = mysql_stmt_errno(s);
        const char* msg = mysql_stmt_error(s);
        if (err >= 2000) *healthy_flag = false;
        if (creating && err == 1062 && msg && strstr(msg, "username"))
            throw runtime_error("username already exists");
        cerr << "mysql stmt error " << err << endl;
        throw runtime_error("database operation failed");
    }

    void execute(MYSQL_BIND* params, bool creating = false) {
        if (params && mysql_stmt_bind_param(s, params) != 0) fail(creating);
        if (mysql_stmt_execute(s) != 0) fail(creating);
    }

    void store_result() {
        if (mysql_stmt_store_result(s) != 0) fail();
    }
};

void bind_str_in(MYSQL_BIND& b, const string& v, unsigned long& len) {
    memset(&b, 0, sizeof b);
    len = static_cast<unsigned long>(v.size());
    b.buffer_type = MYSQL_TYPE_STRING;
    b.buffer = const_cast<char*>(v.data());
    b.buffer_length = len;
    b.length = &len;
}

void bind_blob_in(MYSQL_BIND& b, const void* ptr, size_t sz, unsigned long& len) {
    memset(&b, 0, sizeof b);
    len = static_cast<unsigned long>(sz);
    b.buffer_type = MYSQL_TYPE_BLOB;
    b.buffer = const_cast<void*>(ptr);
    b.buffer_length = len;
    b.length = &len;
}

void bind_u64_in(MYSQL_BIND& b, unsigned long long& v) {
    memset(&b, 0, sizeof b);
    b.buffer_type = MYSQL_TYPE_LONGLONG;
    b.is_unsigned = true;
    b.buffer = &v;
}

void bind_i8_in(MYSQL_BIND& b, signed char& v) {
    memset(&b, 0, sizeof b);
    b.buffer_type = MYSQL_TYPE_TINY;
    b.buffer = &v;
}

string hash_pass(const string& p, const string& salt) {
    check_password(p);
    crypt_data data{};
    string setting = "$6$" + salt + "$";
    auto h = crypt_r(p.c_str(), setting.c_str(), &data);
    string out = (h && h[0] != '*') ? string(h) : string();
    OPENSSL_cleanse(&data, sizeof data);
    cleanse_string(setting);
    if (out.empty()) throw runtime_error("password hashing failed");
    return out;
}

Id create_user(PooledDb& db, const string& name, const string& p, bool admin) {
    check_username(name);
    string salt = random_hex(8);
    string hash = hash_pass(p, salt);
    string role = admin ? "admin" : "normal";
    signed char is_adm = admin ? 1 : 0;

    Stmt st(db, "INSERT INTO user_info(username,salt,encrypted_password,is_admin,role) VALUES(?,?,?,?,?)");
    MYSQL_BIND params[5]{};
    unsigned long l_name = 0, l_salt = 0, l_hash = 0, l_role = 0;
    bind_str_in(params[0], name, l_name);
    bind_str_in(params[1], salt, l_salt);
    bind_str_in(params[2], hash, l_hash);
    bind_i8_in(params[3], is_adm);
    bind_str_in(params[4], role, l_role);
    try {
        st.execute(params, true);
    } catch (...) {
        cleanse_string(hash);
        throw;
    }
    cleanse_string(hash);
    return static_cast<Id>(mysql_stmt_insert_id(st.s));
}

string path_of(Id id) { return ".state/f/" + to_string(id) + ".bin"; }
} // namespace

void db_pool_shutdown() { pool().shutdown(); }

void check_password(const string& p) {
    if (p.empty() || p.size() > 100 || p.find(char(0)) != string::npos)
        throw runtime_error("password length must be 1 to 100 bytes");
}

void check_username(const string& name) {
    if (name.empty() || name.size() > 50 ||
        name.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_-") != string::npos)
        throw runtime_error("username must be 1 to 50 ASCII letters, digits, underscores, or hyphens");
}

string random_hex(size_t bytes) {
    string s;
    s.reserve(bytes * 2);
    for (size_t i = 0; i < bytes; i++) {
        unsigned char b = 0;
        if (getrandom(&b, 1, 0) != 1) throw runtime_error("random number generation failed");
        s += "0123456789abcdef"[b >> 4];
        s += "0123456789abcdef"[b & 15];
    }
    return s;
}

void check_available(const string& name) {
    check_username(name);
    PooledDb db;
    Stmt st(db, "SELECT id FROM user_info WHERE username=?");
    MYSQL_BIND p{};
    unsigned long l_name = 0;
    bind_str_in(p, name, l_name);
    st.execute(&p);
    st.store_result();
    if (mysql_stmt_num_rows(st.s) > 0) throw runtime_error("username already exists");
}

void make_admin(const string& name, const string& pass) {
    PooledDb db;
    create_user(db, name, pass, true);
}

User login(const string& name, const string& pass) {
    check_username(name);
    PooledDb db;
    Stmt st(db, "SELECT id,salt,encrypted_password,is_admin FROM user_info WHERE username=?");
    MYSQL_BIND p{};
    unsigned long l_name = 0;
    bind_str_in(p, name, l_name);
    st.execute(&p);
    st.store_result();

    unsigned long long uid = 0;
    char salt_buf[64]{};
    char hash_buf[160]{};
    signed char is_adm = 0;
    unsigned long l_salt = 0, l_hash = 0;
    MysqlBool n0 = 0, n1 = 0, n2 = 0, n3 = 0;

    MYSQL_BIND out[4]{};
    out[0].buffer_type = MYSQL_TYPE_LONGLONG;
    out[0].is_unsigned = true;
    out[0].buffer = &uid;
    out[0].is_null = &n0;

    out[1].buffer_type = MYSQL_TYPE_STRING;
    out[1].buffer = salt_buf;
    out[1].buffer_length = sizeof salt_buf;
    out[1].length = &l_salt;
    out[1].is_null = &n1;

    out[2].buffer_type = MYSQL_TYPE_STRING;
    out[2].buffer = hash_buf;
    out[2].buffer_length = sizeof hash_buf;
    out[2].length = &l_hash;
    out[2].is_null = &n2;

    out[3].buffer_type = MYSQL_TYPE_TINY;
    out[3].buffer = &is_adm;
    out[3].is_null = &n3;

    if (mysql_stmt_bind_result(st.s, out) != 0) st.fail();
    int rc = mysql_stmt_fetch(st.s);
    bool found = (rc == 0);
    if (rc != 0 && rc != MYSQL_NO_DATA) st.fail();

    string salt = (found && !n1) ? string(salt_buf, l_salt) : "0000000000000000";
    string expected = (found && !n2) ? string(hash_buf, l_hash) : string();
    OPENSSL_cleanse(hash_buf, sizeof hash_buf);

    // Always run SHA-512 crypt_r and constant-time compare to eliminate user-enumeration timing leaks.
    string supplied = hash_pass(pass, salt);
    supplied.resize(121, '\0');
    expected.resize(121, '\0');
    int cmp = CRYPTO_memcmp(supplied.data(), expected.data(), 121);
    cleanse_string(supplied);
    cleanse_string(expected);
    if (cmp != 0 || !found) throw runtime_error("login failed");
    return {static_cast<Id>(uid), name, is_adm != 0};
}

Record enroll(const string& name, const string& pass, const Feature& f) {
    PooledDb db;
    db.exec_simple("START TRANSACTION");
    Id id = create_user(db, name, pass, false);
    auto path = path_of(id);
    filesystem::create_directories(".state/f");
    static_assert(sizeof(Feature) == 264 * sizeof(float));
    string tmp = path + ".tmp.XXXXXX";
    int fd = mkstemp(tmp.data());
    if (fd < 0) throw runtime_error("failed to create temporary feature file");
    bool published = false, committing = false;
    try {
        for (size_t sent = 0; sent < sizeof f;) {
            auto n = write(fd, reinterpret_cast<const char*>(&f) + sent, sizeof f - sent);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) throw runtime_error("failed to write feature file");
            sent += static_cast<size_t>(n);
        }
        if (fsync(fd)) throw runtime_error("failed to fsync feature file");
        int rc = close(fd);
        fd = -1;
        if (rc || rename(tmp.c_str(), path.c_str())) throw runtime_error("failed to publish feature file");
        published = true;
        int dir = open(".state/f", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        if (dir < 0) throw runtime_error("failed to open feature directory");
        rc = fsync(dir);
        close(dir);
        if (rc) throw runtime_error("failed to fsync feature directory");

        Stmt st(db, "INSERT INTO face_features(user_id,feature_path,feature_blob) VALUES(?,?,?)");
        MYSQL_BIND params[3]{};
        unsigned long long uid = id;
        unsigned long l_path = 0, l_blob = 0;
        bind_u64_in(params[0], uid);
        bind_str_in(params[1], path, l_path);
        bind_blob_in(params[2], &f, sizeof f, l_blob);
        st.execute(params);

        committing = true;
        db.exec_simple("COMMIT");
    } catch (...) {
        if (fd >= 0) close(fd);
        if (!published) {
            unlink(tmp.c_str());
        } else if (!committing || (mysql_errno(db.c) > 0 && mysql_errno(db.c) < 2000)) {
            if (unlink(path.c_str())) cerr << "feature cleanup failed id=" << id << endl;
        } else {
            cerr << "commit outcome uncertain, reconcile feature id=" << id << endl;
        }
        // PooledDb destructor rolls back any uncommitted transaction before returning connection.
        throw;
    }
    return {{id, name, false}, f.embedding};
}

Records preload() {
    PooledDb db;
    Stmt st(db,
            "SELECT u.id,u.username,f.feature_path,f.feature_blob "
            "FROM face_features f JOIN user_info u ON u.id=f.user_id "
            "WHERE u.is_admin=0 ORDER BY u.id");
    st.execute(nullptr);
    st.store_result();

    unsigned long long uid = 0;
    char uname_buf[64]{};
    char path_buf[300]{};
    Feature blob_feat{};
    unsigned long l_uname = 0, l_path = 0, l_blob = 0;
    MysqlBool n0 = 0, n1 = 0, n2 = 0, n3 = 0;

    MYSQL_BIND out[4]{};
    out[0].buffer_type = MYSQL_TYPE_LONGLONG;
    out[0].is_unsigned = true;
    out[0].buffer = &uid;
    out[0].is_null = &n0;

    out[1].buffer_type = MYSQL_TYPE_STRING;
    out[1].buffer = uname_buf;
    out[1].buffer_length = sizeof uname_buf;
    out[1].length = &l_uname;
    out[1].is_null = &n1;

    out[2].buffer_type = MYSQL_TYPE_STRING;
    out[2].buffer = path_buf;
    out[2].buffer_length = sizeof path_buf;
    out[2].length = &l_path;
    out[2].is_null = &n2;

    out[3].buffer_type = MYSQL_TYPE_BLOB;
    out[3].buffer = &blob_feat;
    out[3].buffer_length = sizeof blob_feat;
    out[3].length = &l_blob;
    out[3].is_null = &n3;

    if (mysql_stmt_bind_result(st.s, out) != 0) st.fail();
    Records records;
    for (;;) {
        int rc = mysql_stmt_fetch(st.s);
        if (rc == MYSQL_NO_DATA) break;
        if (rc != 0 && rc != MYSQL_DATA_TRUNCATED) st.fail();
        Id id = static_cast<Id>(uid);
        string uname = n1 ? string() : string(uname_buf, min<unsigned long>(l_uname, sizeof uname_buf));
        string fpath = n2 ? string() : string(path_buf, min<unsigned long>(l_path, sizeof path_buf));
        if (fpath != path_of(id)) {
            cerr << "skip feature path id=" << id << endl;
            continue;
        }
        Feature f{};
        ifstream in(fpath, ios::binary);
        if (!in.read(reinterpret_cast<char*>(&f), sizeof f) || in.peek() != EOF ||
            !all_of(f.embedding.begin(), f.embedding.end(), [](float v) { return isfinite(v); }) ||
            !all_of(f.points.begin(), f.points.end(), [](float v) { return isfinite(v); }) ||
            all_of(f.embedding.begin(), f.embedding.end(), [](float v) { return v == 0; })) {
            cerr << "skip missing or corrupt feature id=" << id << endl;
            continue;
        }
        if (!n3) {
            if (l_blob != sizeof f || memcmp(&f, &blob_feat, sizeof f) != 0) {
                cerr << "skip feature file/blob mismatch id=" << id << endl;
                continue;
            }
        }
        records.emplace(id, Record{{id, move(uname), false}, f.embedding});
    }
    return records;
}

Id punch(Id id) {
    PooledDb db;
    Stmt st(db, "INSERT INTO attendance(user_id) VALUES(?)");
    MYSQL_BIND p{};
    unsigned long long uid = id;
    bind_u64_in(p, uid);
    st.execute(&p);
    return static_cast<Id>(mysql_stmt_insert_id(st.s));
}

string history(Id id) {
    PooledDb db;
    const char* sql = id
        ? "SELECT a.id,u.username,DATE_FORMAT(a.check_time,'%Y-%m-%d %H:%i:%s') "
          "FROM attendance a JOIN user_info u ON a.user_id=u.id WHERE a.user_id=? ORDER BY a.id DESC LIMIT 10"
        : "SELECT a.id,u.username,DATE_FORMAT(a.check_time,'%Y-%m-%d %H:%i:%s') "
          "FROM attendance a JOIN user_info u ON a.user_id=u.id ORDER BY a.id DESC LIMIT 10";
    Stmt st(db, sql);
    MYSQL_BIND p{};
    unsigned long long uid = id;
    if (id) {
        bind_u64_in(p, uid);
        st.execute(&p);
    } else {
        st.execute(nullptr);
    }
    st.store_result();

    unsigned long long aid = 0;
    char uname_buf[64]{};
    char time_buf[32]{};
    unsigned long l_uname = 0, l_time = 0;
    MysqlBool n0 = 0, n1 = 0, n2 = 0;

    MYSQL_BIND out[3]{};
    out[0].buffer_type = MYSQL_TYPE_LONGLONG;
    out[0].is_unsigned = true;
    out[0].buffer = &aid;
    out[0].is_null = &n0;

    out[1].buffer_type = MYSQL_TYPE_STRING;
    out[1].buffer = uname_buf;
    out[1].buffer_length = sizeof uname_buf;
    out[1].length = &l_uname;
    out[1].is_null = &n1;

    out[2].buffer_type = MYSQL_TYPE_STRING;
    out[2].buffer = time_buf;
    out[2].buffer_length = sizeof time_buf;
    out[2].length = &l_time;
    out[2].is_null = &n2;

    if (mysql_stmt_bind_result(st.s, out) != 0) st.fail();
    string s = "id username check_time";
    for (;;) {
        int rc = mysql_stmt_fetch(st.s);
        if (rc == MYSQL_NO_DATA) break;
        if (rc != 0) st.fail();
        s += "\n" + to_string(aid) + " " +
             string(uname_buf, l_uname) + " " +
             string(time_buf, l_time);
    }
    return s;
}

string edit_time(const string& value) {
    const auto sep = value.find(' ');
    const char* bad = "expected format: <record_id> YYYY-MM-DD HH:MM:SS";
    if (sep == string::npos || !sep || value.size() != sep + 20) throw runtime_error(bad);
    Id id = 0;
    auto parsed = from_chars(value.data(), value.data() + sep, id);
    if (parsed.ec != errc{} || parsed.ptr != value.data() + sep || id == 0) throw runtime_error(bad);
    string stamp = value.substr(sep + 1), mask = "0000-00-00 00:00:00";
    for (size_t i = 0; i < mask.size(); ++i)
        if (mask[i] == '0' ? (stamp[i] < '0' || stamp[i] > '9') : stamp[i] != mask[i]) throw runtime_error(bad);
    auto num = [&](int i) { return stoi(stamp.substr(i, 2)); };
    int y = stoi(stamp.substr(0, 4)), m = num(5), day = num(8);
    int days[] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (y % 4 == 0 && (y % 100 != 0 || y % 400 == 0)) days[2]++;
    if (y < 1970 || y > 2038 || m < 1 || m > 12 || day < 1 || day > days[m] ||
        num(11) > 23 || num(14) > 59 || num(17) > 59)
        throw runtime_error("invalid timestamp");

    PooledDb db;
    db.exec_simple("START TRANSACTION");
    {
        Stmt st(db, "SELECT DATE_FORMAT(check_time,'%Y-%m-%d %H:%i:%s') FROM attendance WHERE id=? FOR UPDATE");
        MYSQL_BIND p{};
        unsigned long long aid = id;
        bind_u64_in(p, aid);
        st.execute(&p);
        st.store_result();

        char cur_buf[32]{};
        unsigned long l_cur = 0;
        MysqlBool n0 = 0;
        MYSQL_BIND out{};
        out.buffer_type = MYSQL_TYPE_STRING;
        out.buffer = cur_buf;
        out.buffer_length = sizeof cur_buf;
        out.length = &l_cur;
        out.is_null = &n0;
        if (mysql_stmt_bind_result(st.s, &out) != 0) st.fail();
        int rc = mysql_stmt_fetch(st.s);
        if (rc == MYSQL_NO_DATA) throw runtime_error("record not found");
        if (rc != 0) st.fail();
        bool same = (!n0 && string(cur_buf, l_cur) == stamp);
        if (!same) {
            Stmt up(db, "UPDATE attendance SET check_time=? WHERE id=?");
            MYSQL_BIND up_p[2]{};
            unsigned long l_stamp = 0;
            bind_str_in(up_p[0], stamp, l_stamp);
            bind_u64_in(up_p[1], aid);
            up.execute(up_p);
        }
        db.exec_simple("COMMIT");
        return same ? "unchanged" : "updated";
    }
}
