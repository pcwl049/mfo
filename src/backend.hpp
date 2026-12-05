#pragma once
#include "host_options.hpp"
#include "catalog_watcher.hpp"
#include "network.hpp"
#include "runtime.hpp"
#include "receiver_service.hpp"
#include <chrono>
#include <future>

namespace host {
// A single owner serializes tick() and commands. Both the desktop shell and
// the console use this session; no window or rendering context is required.
class Backend {
public:
    explicit Backend(Options options);
    ~Backend();
    void tick();
    void shutdown();
    void query_endpoint(int port);
    void retry_udp();
    bool manual_query_pending() const noexcept { return manual_query_pending_; }
    bool connected() const noexcept { return query.http_port != 0; }
    void set_user_paused(bool paused) { runtime.set_user_paused(paused); }
    bool user_paused() const noexcept { return runtime.user_paused(); }

    Runtime runtime;
    QuerySnapshot query;
    std::string catalog_error, avatar, socket_error, receiver_error, query_status = "尚未查询";
    bool querying{};
    uint16_t listen{}, target{};
    uint64_t sent{}, received{}, catalog_revision{};
    uint16_t http_port() const;
    std::string receiver_status() const;
    std::vector<ModuleIssue> issues() const;
private:
    using Clock = std::chrono::steady_clock;
    Options options_;
    CatalogWatcher watcher_;
    std::vector<std::string> subscriptions() const;
    std::unique_ptr<UdpTransport> udp_;
    std::unique_ptr<ReceiverService> receiver_;
    std::future<QuerySnapshot> probe_;
    Clock::time_point bind_after_{}, query_after_{}, receiver_after_{}, last_udp_{};
    unsigned missed_queries_{};
    uint64_t generation_{}, capability_revision_{}, pending_generation_{}, pending_revision_{};
    uint16_t requested_http_{};
    bool closed_{}, refresh_{}, manual_query_pending_{};
    void bind();
    struct FaceListener {
        uint16_t port{};
        bool reserved{};
        std::unique_ptr<UdpTransport> socket;
        Clock::time_point retry_after{};
        std::string error;
    };
    std::map<std::string, FaceListener, std::less<>> face_listeners_;
    std::vector<ModuleIssue> face_input_issues_;
    uint64_t face_input_generation_{};
    std::size_t face_poll_start_{};
    Clock::time_point last_face_poll_{};
    bool face_query_pending_{};
    void poll_face_inputs(Clock::time_point now);
    void close_face_inputs();
    void publish_catalog();
    void report_avatar_state();
    std::map<std::string, Value> udp_during_query_;
    bool avatar_state_dirty_ = true;
    Clock::time_point next_state_report_{};
    void reset_avatar(const std::string& id);
    void poll_query();
    void send(const Bytes& bytes);
};
}
