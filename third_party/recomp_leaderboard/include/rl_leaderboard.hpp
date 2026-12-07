// Recomp global leaderboard client (Windows: WinHTTP + BCrypt, no other deps).
// Shared by every recomp; canonical copy: D:/Arcade/AI/recomp-leaderboard/client.
//
// Bandwidth policy: nothing is fetched until the player opens a leaderboard
// page; a page or rank is refetched at most once per min_refresh_seconds
// (unless forced), revalidated with ETag (304 = no body), and cached on disk
// so offline players still see the last known rankings. Scores are queued on
// disk and sent in batches with exponential backoff.
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace rl::lb {

struct Row {
    int rank = 0;
    std::uint64_t score = 0;
    std::string name;
    std::int64_t ts = 0;
    std::string pid;
    bool verified = false;   // a replay of this run was re-simulated and confirmed (server column 6)
    // ext=2 columns (absent from older servers): the score id of a playable replay
    // (0 = none), enemies killed and character id (-1 = the run's client did not send them).
    std::uint64_t replay_id = 0;
    int kills = -1, character = -1;
    // ext=3 column (absent from older servers): build/version label the score was made on.
    std::string version;
    // ext=4 column (absent from older servers): player deaths in the run (-1 = absent).
    int deaths = -1;
};

// A downloaded replay (GET /v1/replay?id=...).
enum class ReplayFetch { None, Loading, Ready, Failed };

struct Page {
    std::string board, period;
    int offset = 0, total = 0;
    std::int64_t generated = 0;
    std::vector<Row> rows;
};

struct MyRank {
    bool found = false;
    int rank = 0, total = 0;
    std::uint64_t score = 0;
    std::string name;
    std::int64_t ts = 0;
};

struct Submitted {
    std::string board, name;
    std::uint64_t score = 0;
    bool fresh = false;
    int rank = 0;
};

struct Config {
    std::wstring url;            // e.g. https://recomp-leaderboard.NAME.workers.dev
    std::string game;            // e.g. smashtv
    std::string version;         // build label sent with submissions
    std::string key;             // optional HMAC key (matches Worker secret KEY_<game>)
    std::wstring data_dir;       // per-game folder for queue and cache
    std::wstring identity_dir;   // optional; default %LOCALAPPDATA%\RecompLeaderboard (shared install id)
    int min_refresh_seconds = 120;   // reopening a board within this uses the cache
    int page_size = 50;
};

// Pure helpers (unit-testable without network).
bool parse_page(const std::string& body, Page& out);
bool parse_rank(const std::string& body, MyRank& out);
std::vector<Submitted> parse_submit(const std::string& body);
std::string form_escape(const std::string& s);
std::string sha256_hex(const std::string& s);
std::string hmac_sha256_hex(const std::string& key, const std::string& msg);
std::string pid_from_install_id(const std::string& install_id_hex);
bool valid_name(const std::string& name);

class Client {
public:
    Client() = default;
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;
    ~Client() { stop(); }

    bool start(const Config& config);
    void stop();
    bool started() const { return started_; }
    bool configured() const { return started_ && !config_.url.empty(); }
    std::string pid() const;

    // Queue a score (persisted). Duplicate (board,name,score) in the queue is ignored.
    // `replay` (optional, at most 1 MB) is uploaded after the server accepts the score as
    // new, so the run can be verified by re-simulation. It is kept on disk until sent.
    // `kills` and `character` (-1 = unknown) are shown next to the score on the boards.
    // `settings` (optional, [0-9.] only, at most 256 chars) is the game's operator settings
    // for the run, sent as c=; a Worker with a per-game "factory" rule refuses others.
    void submit(const std::string& board, const std::string& name, std::uint64_t score,
                const std::vector<std::uint8_t>& replay = {}, int kills = -1, int character = -1,
                const std::string& settings = {}, int deaths = -1);
    // Download one stored replay by Row::replay_id (the most recent few stay in memory, the last 16 on disk).
    void request_replay(std::uint64_t replay_id);
    ReplayFetch replay(std::uint64_t replay_id, std::vector<std::uint8_t>* out = nullptr) const;
    // Drops a replay from the memory and disk caches (the owner found it unplayable).
    void forget_replay(std::uint64_t replay_id);
    // True when this replay is already ready in memory or cached on disk (plays offline / instantly).
    bool has_cached_replay(std::uint64_t replay_id) const;
    // Fetch a page / the local player's rank unless fresh (force skips the age check).
    void request(const std::string& board, const std::string& period, int offset, bool force = false);
    void request_rank(const std::string& board, const std::string& period, bool force = false);

    bool page(const std::string& board, const std::string& period, int offset, Page& out,
              std::int64_t* fetched_unix = nullptr) const;
    bool rank(const std::string& board, const std::string& period, MyRank& out) const;
    bool loading(const std::string& board, const std::string& period, int offset) const;
    std::size_t pending() const;
    bool offline() const { return offline_; }
    std::string last_error() const;
    std::vector<Submitted> take_submitted();
    std::uint64_t revision() const { return revision_; }
    int page_size() const { return config_.page_size; }

private:
    struct Job { int kind = 0; std::string board, period; int offset = 0; };
    struct Cached { std::string body, etag; std::int64_t fetched = 0; std::int64_t tried = 0; };
    struct Pending { std::string board, name; std::uint64_t score = 0; std::string replay; bool sent = false;
                     int kills = -1, character = -1; std::string settings; int deaths = -1; };
    struct Download { ReplayFetch state = ReplayFetch::None; std::vector<std::uint8_t> bytes; std::uint64_t used = 0; };
    std::wstring download_file(std::uint64_t replay_id) const;
    void prune_download_cache() const;

    void run();
    void fetch(const Job& job);
    void flush();
    void save_pending_locked() const;
    void load_disk();
    std::wstring cache_file(const std::string& key) const;
    static std::string key_of(int kind, const std::string& board, const std::string& period, int offset);
    int http(const wchar_t* method, const std::string& path, const std::string& body,
             const std::string& etag, std::string& out_body, std::string& out_etag,
             const wchar_t* content_type = L"application/x-www-form-urlencoded");
    void upload_replay();
    void download_replay(std::uint64_t replay_id);
    std::wstring replay_file(const std::string& hash) const;

    Config config_;
    std::string install_id_, pid_;
    bool started_ = false;
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Job> jobs_;
    std::map<std::string, Cached> cache_;
    std::map<std::string, bool> inflight_;
    std::vector<Pending> pending_;
    std::map<std::uint64_t, Download> downloads_;
    std::deque<std::uint64_t> replay_jobs_;
    std::uint64_t download_clock_ = 0;
    std::vector<Submitted> submitted_;
    std::string error_;
    std::int64_t retry_at_ = 0;
    int backoff_ = 15;
    std::atomic<bool> stop_{false}, offline_{false};
    std::atomic<std::uint64_t> revision_{1};
    std::thread thread_;
};

}  // namespace rl::lb
