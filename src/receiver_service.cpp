#include "receiver_service.hpp"
#include "receiver_mdns.hpp"
#include <winsock2.h>
#include <windows.h>
#include <ws2tcpip.h>
#include <windns.h>
#include <iphlpapi.h>
#include <nlohmann/json.hpp>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <mutex>
#include <optional>
#include <random>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <thread>

namespace host {
namespace {
using namespace std::chrono_literals;
using Json = nlohmann::json;
struct Wsa {
    Wsa() {
        WSADATA data{};
        if (int rc = WSAStartup(MAKEWORD(2, 2), &data))
            throw std::runtime_error("OSCQuery Winsock startup: " + std::to_string(rc));
    }
    ~Wsa() { WSACleanup(); }
};
struct Socket {
    SOCKET value = INVALID_SOCKET;
    ~Socket() { if (value != INVALID_SOCKET) closesocket(value); }
    Socket() = default;
    explicit Socket(SOCKET s) : value(s) {}
    Socket(const Socket&) = delete;
};

// Opt in to a single connected physical Ethernet/Wi-Fi interface with multicast.
// Avoid publishing on VPNs or virtual adapters; prefer Windows' lower IPv4 metric.
DWORD advertisement_interface(bool multicast, DWORD& address) {
    if (!multicast) {
        DWORD index{};
        return GetBestInterface(htonl(INADDR_LOOPBACK), &index) == NO_ERROR ? index : 0;
    }
    ULONG size = 15000;
    std::vector<BYTE> buffer;
    ULONG result;
    do {
        buffer.resize(size);
        result = GetAdaptersAddresses(AF_INET, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
            GAA_FLAG_SKIP_DNS_SERVER, nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &size);
    } while (result == ERROR_BUFFER_OVERFLOW);
    if (result != NO_ERROR) return 0;
    DWORD index{};
    ULONG metric = (std::numeric_limits<ULONG>::max)();
    for (auto* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()); a; a = a->Next) {
        if (!a->IfIndex || a->OperStatus != IfOperStatusUp || !a->FirstUnicastAddress ||
            (a->Flags & IP_ADAPTER_NO_MULTICAST) || a->Ipv4Metric > metric ||
            (a->IfType != IF_TYPE_ETHERNET_CSMACD && a->IfType != IF_TYPE_IEEE80211)) continue;
        MIB_IF_ROW2 row{};
        row.InterfaceLuid = a->Luid;
        if (GetIfEntry2(&row) != NO_ERROR || !row.InterfaceAndOperStatusFlags.HardwareInterface) continue;
        metric = a->Ipv4Metric;
        index = a->IfIndex;
        address = reinterpret_cast<const sockaddr_in*>(a->FirstUnicastAddress->Address.lpSockaddr)->sin_addr.s_addr;
    }
    return index;
}
// The DNS API holds a raw callback context until each asynchronous operation
// completes. Retain just this registration across service shutdown, never the host.
class Advertisement : public std::enable_shared_from_this<Advertisement> {
    enum class Phase { idle, registering, published, removing, done };
    DNS_SERVICE_REGISTER_REQUEST request_{};
    DNS_SERVICE_CANCEL cancel_{};
    std::mutex mutex_;
    Phase phase_ = Phase::idle;
    bool stopping_ = false;
    std::shared_ptr<Advertisement> pending_;
    std::atomic<DWORD> status_ = DNS_REQUEST_PENDING;

    static void WINAPI complete(DWORD result, void* context, PDNS_SERVICE_INSTANCE copy) {
        auto self = static_cast<Advertisement*>(context)->shared_from_this();
        if (copy && copy != self->request_.pServiceInstance) DnsServiceFreeInstance(copy);
        bool remove = false;
        {
            std::lock_guard lock(self->mutex_);
            if (self->phase_ == Phase::registering && result == ERROR_SUCCESS) {
                self->status_ = result;
                remove = self->stopping_;
                self->phase_ = remove ? Phase::removing : Phase::published;
            } else {
                self->status_ = result;
                self->phase_ = Phase::done;
            }
            if (!remove) self->pending_.reset();
        }
        if (remove) self->deregister();
    }
    void deregister() {
        auto result = DnsServiceDeRegister(&request_, nullptr);
        if (result != DNS_REQUEST_PENDING) complete(result, this, nullptr);
    }
public:
    ~Advertisement() {
        if (request_.pServiceInstance) DnsServiceFreeInstance(request_.pServiceInstance);
    }
    void start(const std::wstring& name, const std::wstring& hostname, WORD port, DWORD index) {
        IP4_ADDRESS address = htonl(INADDR_LOOPBACK);
        if (!index) {
            status_ = ERROR_NOT_FOUND;
            return;
        }
        request_.pServiceInstance = DnsServiceConstructInstance(
            name.c_str(), hostname.c_str(), &address, nullptr, port, 0, 0, 0, nullptr, nullptr);
        if (!request_.pServiceInstance) {
            status_ = ERROR_NOT_ENOUGH_MEMORY;
            return;
        }
        request_.Version = DNS_QUERY_REQUEST_VERSION1;
        request_.InterfaceIndex = index;
        request_.pRegisterCompletionCallback = complete;
        request_.pQueryContext = this;
        phase_ = Phase::registering;
        pending_ = shared_from_this();
        auto result = DnsServiceRegister(&request_, &cancel_);
        if (result != DNS_REQUEST_PENDING) complete(result, this, nullptr);
    }
    void stop() {
        bool remove = false;
        bool cancel = false;
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
            if (phase_ == Phase::published) {
                phase_ = Phase::removing;
                pending_ = shared_from_this();
                remove = true;
            } else {
                cancel = phase_ == Phase::registering;
            }
        }
        if (remove) deregister();
        if (cancel) DnsServiceRegisterCancel(&cancel_);
    }
    std::string status() const {
        auto result = status_.load();
        if (result == ERROR_SUCCESS) return "registered";
        if (result == DNS_REQUEST_PENDING) return "pending";
        return "unavailable (" + std::to_string(result) + ")";
    }
};

void add_path(Json& root, std::string_view address, std::string_view type = {}) {
    if (address.starts_with("osc:")) address.remove_prefix(4);
    if (address.size() <= 1 || address.front() != '/' || address.back() == '/' ||
        address.find("//") != address.npos) return;
    Json* node = &root;
    std::size_t cursor = 1;
    while (cursor < address.size()) {
        auto end = address.find('/', cursor);
        if (end == address.npos) end = address.size();
        auto key = std::string(address.substr(cursor, end - cursor));
        node = &(*node)["CONTENTS"][key];
        (*node)["FULL_PATH"] = address.substr(0, end);
        cursor = end + 1;
    }
    (*node)["ACCESS"] = 2;
    if (!type.empty()) (*node)["TYPE"] = type;
}

std::optional<std::string> decode_path(std::string_view value) {
    std::string decoded;
    for (size_t i = 0; i < value.size(); ++i) {
        if (value[i] != '%') { decoded += value[i]; continue; }
        if (value.size() - i < 3) return {};
        unsigned n{};
        auto first = value.data() + i + 1;
        auto [end, err] = std::from_chars(first, first + 2, n, 16);
        if (err != std::errc{} || end != first + 2) return {};
        decoded += static_cast<char>(n);
        i += 2;
    }
    return decoded;
}
const Json* lookup(const Json& root, std::string_view path) {
    if (path.empty() || path.front() != '/') return nullptr;
    const Json* node = &root;
    size_t cursor = 1;
    while (cursor < path.size()) {
        auto end = path.find('/', cursor);
        if (end == path.npos) end = path.size();
        auto contents = node->find("CONTENTS");
        if (contents == node->end()) return nullptr;
        auto child = contents->find(std::string(path.substr(cursor, end - cursor)));
        if (child == contents->end()) return nullptr;
        node = &*child;
        cursor = end + 1;
    }
    return node;
}
std::string response(const Json& root, const Json& info, const std::string& catalog, const std::string& avatar_state, std::string_view request) {
    std::string status = "404 Not Found";
    std::string body = "{}";
    auto line_end = request.find("\r\n");
    auto first = request.substr(0, line_end);
    if (!first.starts_with("GET ")) {
        status = "405 Method Not Allowed";
    } else {
        auto end = first.find(' ', 4);
        auto target = first.substr(4, end == first.npos ? end : end - 4);
        auto question = target.find('?');
        auto path = decode_path(target.substr(0, question));
        auto attribute = question == target.npos ? std::string_view{} : target.substr(question + 1);
        const Json* node = path ? lookup(root, *path) : nullptr;
        if (node && attribute == "AVATAR_STATE" && *path == "/") {
            status = "200 OK"; body = avatar_state;
        } else if (node && attribute == "MODULES" && *path == "/") {
            status = catalog.empty() ? "503 Service Unavailable" : "200 OK";
            if (!catalog.empty()) body = catalog;
        } else if (node && attribute == "HOST_INFO" && *path == "/") {
            body = info.dump(); status = "200 OK";
        } else if (node && attribute.empty()) {
            body = node->dump(); status = "200 OK";
        } else if (node && node->contains(attribute)) {
            body = Json{{std::string(attribute), node->at(attribute)}}.dump(); status = "200 OK";
        }
    }
    return "HTTP/1.1 " + status + "\r\nContent-Type: application/json; charset=utf-8\r\nConnection: close\r\nContent-Length: " +
        std::to_string(body.size()) + "\r\n\r\n" + body;
}

// Short socket timeouts bound shutdown even when a local client stops reading.
void serve(SOCKET socket, std::stop_token stop, const Json& tree, const Json& info, const std::string& catalog, const std::string& avatar_state) {
    u_long blocking = 0;
    if (ioctlsocket(socket, FIONBIO, &blocking)) return;
    DWORD timeout = 150;
    if (setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout)) ||
        setsockopt(socket, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout))) return;
    std::string header;
    auto deadline = std::chrono::steady_clock::now() + 2s;
    while (!stop.stop_requested() && header.size() < 8192 && std::chrono::steady_clock::now() < deadline) {
        std::array<char, 1024> data;
        int n = recv(socket, data.data(), static_cast<int>(data.size()), 0);
        if (n <= 0) return;
        header.append(data.data(), n);
        if (header.find("\r\n\r\n") == header.npos) continue;
        auto reply = response(tree, info, catalog, avatar_state, header);
        size_t sent = 0;
        while (sent < reply.size() && !stop.stop_requested() && std::chrono::steady_clock::now() < deadline) {
            auto remaining = (std::min)(reply.size() - sent, size_t(65536));
            int wrote = send(socket, reply.data() + sent, static_cast<int>(remaining), 0);
            if (wrote <= 0) return;
            sent += wrote;
        }
        return;
    }
}
} // namespace

struct ReceiverService::Impl {
    Wsa wsa;
    Socket listener;
    struct PublishedCatalog { Json tree; std::string status; };
    std::atomic<std::shared_ptr<const PublishedCatalog>> catalog;
    std::atomic<std::shared_ptr<const std::string>> avatar_state{
        std::make_shared<const std::string>(R"({"avatar_id":null,"parameters":{}})")};
    Json info;
    std::uint16_t port{};
    bool advertising, multicast;
    DWORD interface_index{};
    std::unique_ptr<ReceiverMdns> lan;
    std::string lan_error;
    std::shared_ptr<Advertisement> query = std::make_shared<Advertisement>();
    std::shared_ptr<Advertisement> osc = std::make_shared<Advertisement>();
    std::jthread worker;

    void set_catalog(const std::vector<std::string>& subscriptions, std::string status) {
        Json updated = {{"FULL_PATH", "/"}};
        for (const auto& path : subscriptions) add_path(updated, path);
        add_path(updated, "/avatar/change", "s");
        add_path(updated, "/avatar/avatarfullfacetracking", "T");
        catalog.store(std::make_shared<PublishedCatalog>(PublishedCatalog{std::move(updated), std::move(status)}));
    }

    Impl(std::uint16_t udp, const std::vector<std::string>& subscriptions, bool advertise, bool multicast_interfaces)
        : advertising(advertise), multicast(multicast_interfaces) {
        if (!udp) throw std::invalid_argument("OSCQuery receiver requires a bound UDP port");
        listener.value = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listener.value == INVALID_SOCKET) throw std::runtime_error("Cannot create OSCQuery listener");
        BOOL exclusive = TRUE;
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        int length = sizeof(local);
        if (setsockopt(listener.value, SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                       reinterpret_cast<char*>(&exclusive), sizeof(exclusive)) ||
            bind(listener.value, reinterpret_cast<sockaddr*>(&local), length) ||
            listen(listener.value, SOMAXCONN) ||
            getsockname(listener.value, reinterpret_cast<sockaddr*>(&local), &length))
            throw std::runtime_error("Cannot bind loopback OSCQuery server: " + std::to_string(WSAGetLastError()));
        u_long nonblocking = 1;
        if (ioctlsocket(listener.value, FIONBIO, &nonblocking))
            throw std::runtime_error("Cannot configure OSCQuery listener");
        port = ntohs(local.sin_port);
        auto name = "VRChatOscHost-" + std::to_string(port) + "-" + std::to_string(std::random_device{}());
        info = {{"NAME", name}, {"OSC_IP", "127.0.0.1"}, {"OSC_PORT", udp}, {"OSC_TRANSPORT", "UDP"},
                {"EXTENSIONS", {{"ACCESS", true}}}};
        set_catalog(subscriptions, {});
        worker = std::jthread([this](std::stop_token stop) {
            while (!stop.stop_requested()) {
                fd_set ready;
                FD_ZERO(&ready);
                FD_SET(listener.value, &ready);
                timeval timeout{0, 50000};
                if (select(0, &ready, nullptr, nullptr, &timeout) <= 0) continue;
                Socket client(accept(listener.value, nullptr, nullptr));
                if (client.value != INVALID_SOCKET) {
                    const auto snapshot = catalog.load();
                    serve(client.value, stop, snapshot->tree, info, snapshot->status, *avatar_state.load());
                }
            }
        });
        if (!advertising) return;
        DWORD iface_address{};
        interface_index = advertisement_interface(multicast, iface_address);
        if (multicast) {
            try { lan = std::make_unique<ReceiverMdns>(interface_index, iface_address, name, port, udp); }
            catch (const std::exception& error) { lan_error = error.what(); }
            return;
        }
        auto instance = std::wstring(name.begin(), name.end());
        auto hostname = instance + L".local";
        query->start(instance + L"._oscjson._tcp.local", hostname, port, interface_index);
        osc->start(instance + L"._osc._udp.local", hostname, udp, interface_index);
    }
    ~Impl() {
        worker.request_stop();
        query->stop();
        osc->stop();
    }
};

ReceiverService::ReceiverService(std::uint16_t udp, const std::vector<std::string>& paths, bool advertise,
                                 bool multicast_interfaces)
    : impl_(std::make_unique<Impl>(udp, paths, advertise, multicast_interfaces)) {}
void ReceiverService::set_avatar_state(std::string json) {
    impl_->avatar_state.store(std::make_shared<const std::string>(std::move(json)));
}
void ReceiverService::set_catalog(const std::vector<std::string>& paths, std::string status) {
    impl_->set_catalog(paths, std::move(status));
}
ReceiverService::~ReceiverService() = default;
std::uint16_t ReceiverService::http_port() const noexcept { return impl_->port; }
std::string ReceiverService::publish_status() const {
    if (!impl_->advertising) return "manual (DNS-SD off)";
    if (impl_->multicast) {
        if (!impl_->lan) return "multicast unavailable: " + impl_->lan_error;
        return impl_->lan->status() + " (multicast interface " + std::to_string(impl_->interface_index) + ")";
    }
    return "OSCQuery " + impl_->query->status() + " / OSC " + impl_->osc->status() +
        " (loopback visibility limited; manual UDP available)";
}
} // namespace host
