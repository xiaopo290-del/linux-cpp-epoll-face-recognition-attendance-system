#include "protocol.hpp"
#include "db.hpp"
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <mysql/mysql.h>
#include <openssl/crypto.h>
#include <atomic>
#include <limits>
#include <memory>
#include <sys/stat.h>
#include <sys/file.h>
#include <fcntl.h>
#include <signal.h>
#include <iostream>
#include <algorithm>
#include <mutex>
#include <thread>
#include <functional>
#include <queue>
#include <condition_variable>
#include <unordered_map>
#include <chrono>

using namespace wire;
using namespace std;
using Clock = chrono::steady_clock;

static_assert(atomic<bool>::is_always_lock_free);
static_assert(atomic<int>::is_always_lock_free);

static atomic<bool> stopping{false};
static atomic<int> shutdown_event_fd{-1};

static void finish_signal(int) {
    stopping.store(true, memory_order_relaxed);
    int fd = shutdown_event_fd.load(memory_order_relaxed);
    if (fd >= 0) {
        uint64_t one = 1;
        ssize_t ignored = write(fd, &one, sizeof one);
        (void)ignored;
    }
}

static void cleanse_string(string& s) {
    if (!s.empty()) OPENSSL_cleanse(s.data(), s.size());
    s.clear();
}

static int env_int(const char* name, int fallback, int lo, int hi) {
    const char* raw = getenv(name);
    if (!raw || !*raw) return fallback;
    int v = fallback;
    auto r = from_chars(raw, raw + strlen(raw), v);
    if (r.ec != errc{} || r.ptr != raw + strlen(raw)) return fallback;
    return clamp(v, lo, hi);
}

class Pool {
    mutex lock;
    condition_variable cv;
    queue<function<void()>> jobs;
    vector<thread> threads;
    size_t max_queue;
    bool stop = false;
public:
    Pool(int workers, size_t queue_cap) : max_queue(queue_cap) {
        for (int i = 0; i < workers; i++) {
            threads.emplace_back([this] {
                for (;;) {
                    function<void()> job;
                    {
                        unique_lock<mutex> guard(lock);
                        cv.wait(guard, [this] { return stop || !jobs.empty(); });
                        if (jobs.empty()) return;
                        job = move(jobs.front());
                        jobs.pop();
                    }
                    // Release queue lock before executing inference, DB or network I/O.
                    job();
                }
            });
        }
    }
    bool submit(function<void()> job) {
        {
            lock_guard<mutex> guard(lock);
            if (stop || jobs.size() >= max_queue) return false;
            jobs.push(move(job));
        }
        cv.notify_one();
        return true;
    }
    ~Pool() {
        {
            lock_guard<mutex> guard(lock);
            stop = true;
        }
        cv.notify_all();
        for (auto& t : threads) t.join();
    }
};

struct Request {
    string input, name, password, token, output;
    int stage = 0;
    User user{0, "", false};
    vector<unsigned char> image;
    Clock::time_point created = Clock::now(), progress = created, token_issued{};
    uint64_t seq = 0;
    bool waiting = false, closing = false;
    ~Request() { cleanse_string(password); }
    Request() = default;
    Request(Request&&) = default;
    Request& operator=(Request&&) = default;
    Request(const Request&) = delete;
    Request& operator=(const Request&) = delete;
};

enum class MatchMode { euclidean, pdf_cosine, calibrated_cosine };

static mutex records_lock;
static shared_ptr<const Records> records;
static MatchMode match_mode = MatchMode::euclidean;
static atomic<int> active_anon_scans{0};
static int max_anon_scans = 1;

static bool try_acquire_anon_scan() {
    int cur = active_anon_scans.load(memory_order_relaxed);
    while (cur < max_anon_scans) {
        if (active_anon_scans.compare_exchange_weak(cur, cur + 1, memory_order_acq_rel, memory_order_relaxed))
            return true;
    }
    return false;
}

static string recognize(Request& r) {
    auto f = extract(r.image);
    if (r.stage == IMAGE_REGISTER) {
        auto record = enroll(r.name, r.password, f);
        cleanse_string(r.password);
        lock_guard<mutex> guard(records_lock);
        auto updated = make_shared<Records>(*records);
        updated->emplace(record.user.id, move(record));
        records = move(updated);
        return "registered " + r.name;
    }
    shared_ptr<const Records> snapshot;
    {
        lock_guard<mutex> guard(records_lock);
        snapshot = records;
    }
    float best = -numeric_limits<float>::infinity();
    User chosen{0, "", false};
    bool use_cosine = (match_mode != MatchMode::euclidean);
    auto consider = [&](const Record& item) {
        float score = use_cosine ? cosine128(f.embedding, item.embedding)
                                 : -euclidean128(f.embedding, item.embedding);
        if (score > best || (score == best && item.user.id < chosen.id)) {
            best = score;
            chosen = item.user;
        }
    };
    if (r.user.id) {
        auto it = snapshot->find(r.user.id);
        if (it != snapshot->end()) consider(it->second);
    } else {
        for (const auto& entry : *snapshot) consider(entry.second);
    }
    bool matched = false;
    if (chosen.id) {
        if (match_mode == MatchMode::euclidean) matched = (best >= -0.60f);
        else if (match_mode == MatchMode::pdf_cosine) matched = (best > 0.60f);
        else matched = (best >= 0.9100f);
    }
    if (!matched) throw runtime_error("face mismatch");
    Id id = punch(chosen.id);
    return "attendance " + to_string(id) + " " + chosen.name + " " +
           (use_cosine ? "cosine=" : "distance=") + to_string(use_cosine ? best : -best);
}

static bool dispatch(int fd, Request& r, Pool& pool) {
    bool scan = (r.stage == IMAGE_UPLOAD && !r.user.id);
    if (scan && !try_acquire_anon_scan()) return false;
    bool queued = pool.submit([fd, scan, job = make_shared<Request>(move(r))] {
        Fd owned(fd);
        string response;
        try {
            response = frame(SUCCESS, recognize(*job));
        } catch (const exception& e) {
            response = frame(FAIL, string(e.what()).substr(0, 900));
        }
        cleanse_string(job->password);
        try {
            send_all(fd, response);
        } catch (const exception& e) {
            cerr << e.what() << endl;
        }
        if (scan) active_anon_scans.fetch_sub(1, memory_order_acq_rel);
    });
    if (scan && !queued) active_anon_scans.fetch_sub(1, memory_order_acq_rel);
    return queued;
}

struct Completion {
    int fd;
    uint64_t seq;
    User user{0, "", false};
    int upload = 0;
    string response;
};

struct Mailbox {
    Fd wake{eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC)};
    mutex lock;
    queue<Completion> replies;
    void post(Completion reply) {
        {
            lock_guard<mutex> g(lock);
            replies.push(move(reply));
        }
        uint64_t one = 1;
        while (write(wake.value, &one, sizeof one) < 0 && errno == EINTR) {}
    }
    queue<Completion> take() {
        uint64_t n = 0;
        while (read(wake.value, &n, sizeof n) < 0 && errno == EINTR) {}
        queue<Completion> ready;
        lock_guard<mutex> g(lock);
        ready.swap(replies);
        return ready;
    }
};

static void queue_token(Request& r, int type) {
    r.stage = type;
    r.token = random_hex(16);
    r.token_issued = Clock::now();
    r.output += frame(SUCCESS, r.token);
}

enum class Action { more, done, worker, control };

static Action handle(Request& r, const Train& t) {
    string s(t.value, static_cast<size_t>(t.length));
    if (!r.stage) {
        if (t.type == PING) {
            r.output = frame(SUCCESS, "pong");
            return Action::done;
        }
        if (t.type == IMAGE_UPLOAD_TOKEN && s == "1:N") {
            queue_token(r, IMAGE_UPLOAD);
            return Action::more;
        }
        if (t.type == REGISTER_USERNAME || t.type == LOGIN_USERNAME) {
            check_username(s);
            r.name = s;
            r.stage = (t.type == REGISTER_USERNAME) ? REGISTER_PASSWORD : LOGIN_PASSWORD;
            return Action::more;
        }
    } else if ((r.stage == REGISTER_PASSWORD || r.stage == LOGIN_PASSWORD) && t.type == r.stage) {
        check_password(s);
        r.password = move(s);
        r.stage = (t.type == REGISTER_PASSWORD) ? IMAGE_REGISTER_TOKEN : NORMAL_QUERY;
        return Action::more;
    } else if ((r.stage == IMAGE_REGISTER_TOKEN && t.type == r.stage) || r.stage == NORMAL_QUERY) {
        return Action::control;
    } else if ((r.stage == IMAGE_REGISTER || r.stage == IMAGE_UPLOAD) && t.type == r.stage) {
        if (!r.token.empty()) {
            if (Clock::now() - r.token_issued > chrono::seconds(15))
                throw runtime_error("token expired");
            if (s != r.token) throw runtime_error("token mismatch");
            r.token.clear();
            return Action::more;
        }
        if (s.empty()) {
            if (r.image.empty()) throw runtime_error("empty image");
            return Action::worker;
        }
        if (r.image.size() + s.size() > limit) throw runtime_error("image exceeds 4 MiB");
        r.image.insert(r.image.end(), s.begin(), s.end());
        return Action::more;
    }
    throw runtime_error("invalid request sequence or permission denied");
}

static bool submit_control(Pool& pool, Mailbox& box, int fd, Request& r, const Train& t) {
    string pw_copy;
    if (r.stage == NORMAL_QUERY) {
        pw_copy = move(r.password);
        cleanse_string(r.password);
    }
    return pool.submit([&box, fd, seq = r.seq, name = r.name, password = move(pw_copy),
                        reg = (r.stage == IMAGE_REGISTER_TOKEN), type = t.type,
                        value = string(t.value, static_cast<size_t>(t.length))]() mutable {
        Completion c{};
        c.fd = fd;
        c.seq = seq;
        try {
            if (reg) {
                check_available(name);
                c.upload = IMAGE_REGISTER;
            } else {
                c.user = login(name, password);
                if (type == NORMAL_QUERY) c.response = frame(SUCCESS, history(c.user.id));
                else if (c.user.admin && type == ROOT_QUERY) c.response = frame(SUCCESS, history(0));
                else if (c.user.admin && type == ROOT_EDIT) c.response = frame(SUCCESS, edit_time(value));
                else if (!c.user.admin && type == IMAGE_UPLOAD_TOKEN) c.upload = IMAGE_UPLOAD;
                else throw runtime_error("invalid request sequence or permission denied");
            }
        } catch (const exception& e) {
            c.response = frame(FAIL, string(e.what()).substr(0, 900));
        }
        cleanse_string(password);
        box.post(move(c));
    });
}

static bool flush_output(int fd, Request& r) {
    while (!r.output.empty()) {
        auto n = send(fd, r.output.data(), r.output.size(), MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return true;
        if (n <= 0) return false;
        r.output.erase(0, static_cast<size_t>(n));
        r.progress = Clock::now();
    }
    return !r.closing;
}

struct MysqlRuntime {
    MysqlRuntime() {
        if (mysql_library_init(0, nullptr, nullptr)) throw runtime_error("mysql_library_init");
    }
    ~MysqlRuntime() {
        db_pool_shutdown();
        mysql_library_end();
    }
};

int main(int argc, char** argv) try {
    if (argc == 2 && (string(argv[1]) == "--version" || string(argv[1]) == "-v")) {
        cout << "face_server " << FACE_VERSION << endl;
        return 0;
    }
    umask(0077);
    MysqlRuntime mysql;
    if (argc == 3 && string(argv[1]) == "--admin") {
        string pass;
        getline(cin, pass);
        make_admin(argv[2], pass);
        cleanse_string(pass);
        return 0;
    }
    match_mode = MatchMode::euclidean;
    if (argc == 3) {
        string flag = argv[2];
        if (flag == "--pdf-cosine") match_mode = MatchMode::pdf_cosine;
        else if (flag == "--calibrated-cosine") match_mode = MatchMode::calibrated_cosine;
        else throw runtime_error("invalid arguments");
    } else if (argc > 3) {
        throw runtime_error("invalid arguments");
    }
    int port = argc > 1 ? port_number(argv[1]) : 9090;
    int img_workers = env_int("FACE_IMG_WORKERS", 4, 1, 16);
    int ctrl_workers = env_int("FACE_CTRL_WORKERS", 4, 1, 16);
    size_t queue_cap = static_cast<size_t>(env_int("FACE_QUEUE_CAP", 32, 4, 256));
    max_anon_scans = env_int("FACE_MAX_ANON_SCANS", 1, 1, 16);

    int singleton = open(".state/server.lock", O_CREAT | O_RDWR, 0600);
    Fd singleton_owner(singleton);
    if (singleton < 0 || flock(singleton, LOCK_EX | LOCK_NB))
        throw runtime_error("workspace uninitialized or server already running");

    Fd stop_fd(eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC));
    if (stop_fd.value < 0) throw runtime_error("eventfd initialization failed");
    shutdown_event_fd.store(stop_fd.value, memory_order_release);
    struct sigaction sa{};
    sa.sa_handler = finish_signal;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0; // Explicitly omit SA_RESTART for immediate shutdown wakeup.
    sigaction(SIGINT, &sa, nullptr);
    sigaction(SIGTERM, &sa, nullptr);

    load_models();
    records = make_shared<const Records>(preload());

    int listener = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    int ep = epoll_create1(EPOLL_CLOEXEC);
    if (listener < 0) throw runtime_error("socket failed");
    int one = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    string bind_host = host_address();
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<uint16_t>(port));
    if (inet_pton(AF_INET, bind_host.c_str(), &addr.sin_addr) != 1)
        throw runtime_error("invalid bind address");
    if (ep < 0 || bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof addr) || listen(listener, 128))
        throw runtime_error("listen failed");

    auto watch = [&](int fd) {
        epoll_event e{};
        e.events = EPOLLIN | EPOLLRDHUP;
        e.data.fd = fd;
        return epoll_ctl(ep, EPOLL_CTL_ADD, fd, &e) == 0;
    };
    Mailbox box;
    if (!watch(listener) || !watch(box.wake.value) || !watch(stop_fd.value))
        throw runtime_error("epoll initialization failed");

    unordered_map<int, Request> pending;
    auto detach = [&](int fd) { epoll_ctl(ep, EPOLL_CTL_DEL, fd, nullptr); };
    auto reject = [&](int fd, const string& msg) {
        detach(fd);
        auto reply = frame(FAIL, msg);
        if (send(fd, reply.data(), reply.size(), MSG_NOSIGNAL | MSG_DONTWAIT) != ssize_t(reply.size()))
            cerr << "could not send rejection: " << msg << endl;
        close(fd);
    };
    uint64_t serial = 0;
    const char* rule_name = (match_mode == MatchMode::euclidean) ? "euclidean"
                          : (match_mode == MatchMode::pdf_cosine) ? "pdf-cosine"
                          : "calibrated-cosine";
    {
        Pool pool(img_workers, queue_cap), control(ctrl_workers, queue_cap);
        cout << "ready " << bind_host << ":" << port
             << " cached=" << records->size()
             << " rule=" << rule_name
             << " net=" << (is_serial_net_mode() ? "serial" : "parallel")
             << " workers=" << img_workers << "/" << ctrl_workers << endl;

        auto service = [&](int fd, bool can_read) {
            auto it = pending.find(fd);
            if (it == pending.end()) return;
            Request& r = it->second;
            if (r.waiting) return;
            auto drop = [&] { detach(fd); pending.erase(it); close(fd); };
            try {
                if (can_read && r.output.empty() && !r.closing) {
                    char buf[16384];
                    auto n = recv(fd, buf, sizeof buf, 0);
                    if (n == 0) { drop(); return; }
                    if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) { drop(); return; }
                    if (n > 0) {
                        r.input.append(buf, static_cast<size_t>(n));
                        r.progress = Clock::now();
                    }
                }
                Train t{};
                for (;;) {
                    if (!flush_output(fd, r)) { drop(); return; }
                    if (!r.output.empty() || !parse(r.input, t)) break;
                    auto action = handle(r, t);
                    if (action == Action::done) r.closing = true;
                    if (action == Action::control) {
                        if (!submit_control(control, box, fd, r, t)) throw runtime_error("auth queue full");
                        detach(fd);
                        r.waiting = true;
                        return;
                    }
                    if (action == Action::worker) {
                        detach(fd);
                        auto node = pending.extract(it);
                        if (!dispatch(fd, node.mapped(), pool)) {
                            if (!watch(fd)) { reject(fd, "queue full or scan busy"); return; }
                            auto& refused = pending.try_emplace(fd).first->second;
                            refused.seq = ++serial;
                            refused.closing = true;
                            refused.output = frame(FAIL, "queue full or scan busy");
                            epoll_event writable{};
                            writable.events = EPOLLOUT;
                            writable.data.fd = fd;
                            if (epoll_ctl(ep, EPOLL_CTL_MOD, fd, &writable)) {
                                pending.erase(fd);
                                reject(fd, "queue full or scan busy");
                            }
                        }
                        return;
                    }
                }
            } catch (const exception& e) {
                r.closing = true;
                r.output = frame(FAIL, string(e.what()).substr(0, 900));
                if (!flush_output(fd, r)) { drop(); return; }
            }
            epoll_event e{};
            e.data.fd = fd;
            e.events = r.output.empty() ? (EPOLLIN | EPOLLRDHUP) : EPOLLOUT;
            if (epoll_ctl(ep, EPOLL_CTL_MOD, fd, &e)) drop();
        };

        while (!stopping.load(memory_order_acquire)) {
            epoll_event events[64];
            int n = epoll_wait(ep, events, 64, 200);
            if (n < 0 && errno != EINTR) throw runtime_error("epoll_wait failed");
            for (int i = 0; i < n; i++) {
                int fd = events[i].data.fd;
                if (fd == stop_fd.value) {
                    uint64_t dummy = 0;
                    ssize_t r = read(stop_fd.value, &dummy, sizeof dummy);
                    (void)r;
                    break;
                } else if (fd == listener) {
                    for (int j = 0; j < 32; j++) {
                        int c = accept4(fd, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
                        if (c < 0) break;
                        if (pending.size() >= 256 || !watch(c)) {
                            reject(c, "connection limit reached");
                            continue;
                        }
                        pending.try_emplace(c).first->second.seq = ++serial;
                    }
                } else if (fd == box.wake.value) {
                    auto ready = box.take();
                    for (; !ready.empty(); ready.pop()) {
                        auto& c = ready.front();
                        auto it = pending.find(c.fd);
                        if (it == pending.end() || it->second.seq != c.seq) continue;
                        Request& r = it->second;
                        r.waiting = false;
                        if (!watch(c.fd)) {
                            pending.erase(it);
                            reject(c.fd, "failed to resume connection");
                            continue;
                        }
                        r.user = move(c.user);
                        if (c.upload) {
                            try { queue_token(r, c.upload); }
                            catch (const exception&) {
                                r.closing = true;
                                r.output = frame(FAIL, "token generation failed");
                            }
                        } else {
                            r.closing = true;
                            r.output = move(c.response);
                        }
                        service(c.fd, false);
                    }
                } else {
                    service(fd, (events[i].events & (EPOLLIN | EPOLLRDHUP | EPOLLERR | EPOLLHUP)) != 0);
                }
            }
            auto now = Clock::now();
            for (auto it = pending.begin(); it != pending.end();) {
                auto& r = it->second;
                if (now - r.progress < chrono::seconds(20) && now - r.created < chrono::seconds(120)) {
                    ++it;
                    continue;
                }
                int fd = it->first;
                if (r.output.empty()) reject(fd, "connection timeout");
                else {
                    detach(fd);
                    close(fd);
                    cerr << "write timeout" << endl;
                }
                it = pending.erase(it);
            }
        }
    }
    shutdown_event_fd.store(-1, memory_order_release);
    for (auto& entry : pending) {
        detach(entry.first);
        close(entry.first);
    }
    close(listener);
    close(ep);
    return 0;
} catch (const exception& e) {
    cerr << e.what() << endl;
    return 1;
}
