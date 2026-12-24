#include "net/web_socket.h"

#include <algorithm>
#include <charconv>
#include <deque>
#include <mutex>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winhttp.h>
#endif

namespace tox2::net {

std::optional<WebAddress> parseWebAddress(std::string_view text) {
    WebAddress address;
    if (text.starts_with("wss://")) {
        text.remove_prefix(6);
    } else if (text.starts_with("ws://")) {
        text.remove_prefix(5);
        address.secure = false;
        address.port = 80;
    } else {
        return std::nullopt;
    }
    const auto allowed = [](char sign) { return sign > ' ' && sign <= '~'; };
    if (!std::ranges::all_of(text, allowed)) return std::nullopt;
    const std::size_t slash = std::min(text.find('/'), text.size());
    std::string_view host = text.substr(0, slash);
    address.path = slash == text.size() ? "/" : std::string(text.substr(slash));
    if (const std::size_t colon = host.find(':'); colon != std::string_view::npos) {
        const std::string_view port = host.substr(colon + 1);
        const auto [end, error] = std::from_chars(port.data(), port.data() + port.size(), address.port);
        if (error != std::errc{} || end != port.data() + port.size() || address.port == 0) return std::nullopt;
        host = host.substr(0, colon);
    }
    if (host.empty()) return std::nullopt;
    address.host = host;
    return address;
}

#if defined(_WIN32)

namespace {

// For the name, the connection, the encryption and the answer, each on its own.
constexpr int kGiveUpAfterMs = 15000;
// Far more than the relay's messages have, so that a broken server cannot fill the memory.
constexpr std::size_t kMostMessageBytes = 65536;
constexpr std::size_t kMostUnread = 8192;

std::wstring wide(std::string_view ascii) { return {ascii.begin(), ascii.end()}; }

// The system calls back on its own threads, also for a while after the WebSocket is gone. So every handle that calls
// back keeps this object until the system says that the handle is closed.
class Connection final : public std::enable_shared_from_this<Connection> {
public:
    explicit Connection(WebSocket::Options options) : options_(std::move(options)) {}
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;
    ~Connection() = default;

    void start() {
        const Lock lock(mutex_);
        if (!request()) finish();
    }

    // The WebSocket is gone: nobody is told or asked any more, and the line ends once the last message is out.
    void leave() {
        const Lock lock(mutex_);
        options_.news = nullptr;
        leaving_ = true;
        if (state_ == WebSocket::State::Open) {
            if (!sending_) sendNext();
        } else {
            finish();
        }
    }

    WebSocket::State state() const {
        const Lock lock(mutex_);
        return state_;
    }
    int refusal() const {
        const Lock lock(mutex_);
        return refusal_;
    }
    void send(WebSocket::Message message) {
        const Lock lock(mutex_);
        if (state_ == WebSocket::State::Closed) return;
        unsent_.push_back(std::move(message));
        if (options_.most_unsent != 0 && unsent_.size() > options_.most_unsent) unsent_.pop_front();
        if (state_ == WebSocket::State::Open && !sending_) sendNext();
    }
    std::optional<WebSocket::Message> receive() {
        const Lock lock(mutex_);
        if (received_.empty()) return std::nullopt;
        WebSocket::Message message = std::move(received_.front());
        received_.pop_front();
        return message;
    }

private:
    // The system may call back from inside a call of this class, on the same thread.
    using Lock = std::lock_guard<std::recursive_mutex>;

    // Makes `handle` call back here.
    bool listen(HINTERNET handle) {
        auto* self = new std::shared_ptr<Connection>(shared_from_this());  // the system keeps it, see called()
        DWORD_PTR context = reinterpret_cast<DWORD_PTR>(self);
        if (WinHttpSetOption(handle, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof context) == FALSE) {
            delete self;
            return false;
        }
        if (WinHttpSetStatusCallback(handle, &Connection::called, WINHTTP_CALLBACK_FLAG_ALL_NOTIFICATIONS, 0) ==
            WINHTTP_INVALID_STATUS_CALLBACK) {
            context = 0;
            WinHttpSetOption(handle, WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof context);
            delete self;
            return false;
        }
        return true;
    }

    bool request() {
        const WebAddress& address = options_.address;
        const DWORD proxy =
                address.host == "127.0.0.1" ? WINHTTP_ACCESS_TYPE_NO_PROXY : WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY;
        // The name says which program asks, nothing about the PC or the player.
        session_ =
                WinHttpOpen(L"tox2-versus", proxy, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC);
        if (session_ == nullptr) return false;
        WinHttpSetTimeouts(session_, kGiveUpAfterMs, kGiveUpAfterMs, kGiveUpAfterMs, kGiveUpAfterMs);
        server_ = WinHttpConnect(session_, wide(address.host).c_str(), address.port, 0);
        if (server_ == nullptr) return false;
        request_ = WinHttpOpenRequest(server_, L"GET", wide(address.path).c_str(), nullptr, WINHTTP_NO_REFERER,
                                      WINHTTP_DEFAULT_ACCEPT_TYPES, address.secure ? WINHTTP_FLAG_SECURE : 0);
        if (request_ == nullptr || !listen(request_)) return false;
        DWORD not_needed = WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_AUTHENTICATION;
        WinHttpSetOption(request_, WINHTTP_OPTION_DISABLE_FEATURE, &not_needed, sizeof not_needed);
        if (WinHttpSetOption(request_, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0) == FALSE) return false;
        for (const auto& [name, value] : options_.headers) {
            const std::wstring line = wide(name + ": " + value);
            if (WinHttpAddRequestHeaders(request_, line.c_str(), static_cast<DWORD>(line.size()),
                                         WINHTTP_ADDREQ_FLAG_ADD) == FALSE) {
                return false;
            }
        }
        DWORD_PTR context = 0;
        DWORD size = sizeof context;
        WinHttpQueryOption(request_, WINHTTP_OPTION_CONTEXT_VALUE, &context, &size);
        return WinHttpSendRequest(request_, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, context) !=
               FALSE;
    }

    static void CALLBACK called(HINTERNET handle, DWORD_PTR context, DWORD status, void* info, DWORD /*size*/) {
        auto* self = reinterpret_cast<std::shared_ptr<Connection>*>(context);
        if (self == nullptr) return;
        if (status == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING) {
            delete self;  // the last call for this handle
            return;
        }
        const std::shared_ptr<Connection> connection = *self;
        const Lock lock(connection->mutex_);
        connection->handle(handle, status, info);
    }

    void handle(HINTERNET handle, DWORD status, void* info) {
        if (handle == nullptr || (handle != request_ && handle != socket_)) return;  // closed meanwhile
        switch (status) {
            case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
                if (WinHttpReceiveResponse(request_, nullptr) == FALSE) finish();
                break;
            case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE: answered(); break;
            case WINHTTP_CALLBACK_STATUS_READ_COMPLETE: {
                const auto* part = static_cast<const WINHTTP_WEB_SOCKET_STATUS*>(info);
                arrived(part->eBufferType, part->dwBytesTransferred);
                break;
            }
            case WINHTTP_CALLBACK_STATUS_WRITE_COMPLETE:
                if (in_send_) {
                    sent_at_once_ = true;
                } else {
                    sendNext();
                }
                break;
            case WINHTTP_CALLBACK_STATUS_SHUTDOWN_COMPLETE:
            case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR: finish(); break;
            default: break;
        }
    }

    void answered() {
        DWORD status = 0;
        DWORD size = sizeof status;
        WinHttpQueryHeaders(request_, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
        if (status != HTTP_STATUS_SWITCH_PROTOCOLS) {
            refusal_ = static_cast<int>(status);
            finish();
            return;
        }
        socket_ = WinHttpWebSocketCompleteUpgrade(request_, 0);
        if (socket_ == nullptr || !listen(socket_)) {
            finish();
            return;
        }
        // Nobody may say anything for hours. A line that is gone shows by the pings of those who use this.
        DWORD never = 0;
        WinHttpSetOption(socket_, WINHTTP_OPTION_RECEIVE_TIMEOUT, &never, sizeof never);
        close(request_);
        state_ = WebSocket::State::Open;
        if (options_.news) options_.news();
        receiveNext();
        if (state_ == WebSocket::State::Open) sendNext();
    }

    void receiveNext() {
        // In a loop, not from one callback to the next: with many messages waiting these would pile up.
        do {
            read_at_once_ = false;
            in_receive_ = true;
            const DWORD error = WinHttpWebSocketReceive(socket_, buffer_.data(), static_cast<DWORD>(buffer_.size()),
                                                        nullptr, nullptr);
            in_receive_ = false;
            if (error != NO_ERROR) finish();
        } while (read_at_once_ && socket_ != nullptr);
    }

    void arrived(WINHTTP_WEB_SOCKET_BUFFER_TYPE type, DWORD size) {
        if (type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) {
            finish();
            return;
        }
        partial_.insert(partial_.end(), buffer_.begin(), buffer_.begin() + static_cast<std::ptrdiff_t>(size));
        const bool text = type == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE;
        if (text || type == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE) {
            if (!leaving_) {
                received_.push_back(
                        {.text = text, .bytes = std::move(partial_), .arrived = std::chrono::steady_clock::now()});
            }
            partial_ = {};
            if (options_.news) options_.news();
        }
        if (partial_.size() > kMostMessageBytes || received_.size() > kMostUnread) {
            finish();
            return;
        }
        if (in_receive_) {
            read_at_once_ = true;
        } else {
            receiveNext();
        }
    }

    // Hands over what waits, one message at a time: the system takes the next one only when it is done with the last.
    void sendNext() {
        do {
            sending_ = false;
            if (socket_ == nullptr) return;
            if (unsent_.empty()) {
                if (leaving_ && WinHttpWebSocketShutdown(socket_, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, nullptr,
                                                         0) != NO_ERROR) {
                    finish();
                }
                return;
            }
            in_flight_ = std::move(unsent_.front());
            unsent_.pop_front();
            sending_ = true;
            sent_at_once_ = false;
            in_send_ = true;
            const DWORD error =
                    WinHttpWebSocketSend(socket_,
                                         in_flight_.text ? WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE
                                                         : WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE,
                                         in_flight_.bytes.data(), static_cast<DWORD>(in_flight_.bytes.size()));
            in_send_ = false;
            if (error != NO_ERROR) finish();
        } while (sent_at_once_);
    }

    static void close(HINTERNET& handle) {
        if (handle != nullptr) WinHttpCloseHandle(std::exchange(handle, nullptr));
    }

    void finish() {
        const bool was_closed = state_ == WebSocket::State::Closed;
        state_ = WebSocket::State::Closed;
        sent_at_once_ = read_at_once_ = false;
        unsent_.clear();
        close(socket_);
        close(request_);
        close(server_);
        close(session_);
        if (!was_closed && options_.news) options_.news();
    }

    mutable std::recursive_mutex mutex_;  // everything below
    WebSocket::Options options_;
    HINTERNET session_ = nullptr;
    HINTERNET server_ = nullptr;
    HINTERNET request_ = nullptr;
    HINTERNET socket_ = nullptr;
    WebSocket::State state_ = WebSocket::State::Connecting;
    int refusal_ = 0;
    bool leaving_ = false;

    std::vector<std::uint8_t> buffer_ = std::vector<std::uint8_t>(4096);  // the system writes here
    std::vector<std::uint8_t> partial_;                                   // the beginning of a message
    std::deque<WebSocket::Message> received_;
    bool in_receive_ = false;
    bool read_at_once_ = false;

    std::deque<WebSocket::Message> unsent_;
    WebSocket::Message in_flight_;  // the system reads it until it says that it is done
    bool sending_ = false;
    bool in_send_ = false;
    bool sent_at_once_ = false;
};

class SystemWebSocket final : public WebSocket {
public:
    explicit SystemWebSocket(Options options) : connection_(std::make_shared<Connection>(std::move(options))) {
        connection_->start();
    }
    ~SystemWebSocket() override { connection_->leave(); }
    SystemWebSocket(const SystemWebSocket&) = delete;
    SystemWebSocket& operator=(const SystemWebSocket&) = delete;

    State state() const override { return connection_->state(); }
    int refusal() const override { return connection_->refusal(); }
    void send(Message message) override { connection_->send(std::move(message)); }
    std::optional<Message> receive() override { return connection_->receive(); }

private:
    std::shared_ptr<Connection> connection_;
};

}  // namespace

std::unique_ptr<WebSocket> openWebSocket(WebSocket::Options options) {
    return std::make_unique<SystemWebSocket>(std::move(options));
}

#else

namespace {

class NoWebSocket final : public WebSocket {
public:
    State state() const override { return State::Closed; }
    int refusal() const override { return 0; }
    void send(Message /*message*/) override {}
    std::optional<Message> receive() override { return std::nullopt; }
};

}  // namespace

std::unique_ptr<WebSocket> openWebSocket(WebSocket::Options /*options*/) { return std::make_unique<NoWebSocket>(); }

#endif

}  // namespace tox2::net
