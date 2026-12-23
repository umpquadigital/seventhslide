#include <seventhslide/remote/remote_listener.hpp>

#include <seventhslide/remote/remote_http_util.hpp>

#include <QHostAddress>
#include <QNetworkProxy>
#include <QObject>
#include <QString>
#include <QTcpSocket>
#include <QTimer>

#include <algorithm>
#include <map>
#include <utility>
#include <vector>

namespace seventhslide::remote {

namespace {

class Guard;

} // namespace

struct Listener::State {
    Limits limits;
    /// The HTTP connections open, oldest first.
    std::vector<Guard*> open;

    [[nodiscard]] Guard* find(const QHostAddress& address, quint16 port) const;
    /// Whether one more connection from ``address`` may open, closing
    /// another to make room when that is fair.
    [[nodiscard]] bool make_room(const QString& address);
};

namespace {

/// One connection's limits. A child of its socket, so it lasts as long as
/// the socket does whoever owns it (QHttpServer, then the WebSocket it
/// becomes), and it holds on to no signal of the socket's that must last:
/// an upgrade disconnects them all.
class Guard final : public QObject {
public:
    Guard(QTcpSocket* socket,
          QString address,
          std::shared_ptr<Listener::State> state)
        : QObject(socket)
        , socket_(socket)
        , address_(std::move(address))
        , port_(socket->peerPort())
        , state_(std::move(state))
    {
        timer_.setSingleShot(true);
        timer_.setInterval(state_->limits.answer_within);
        connect(&timer_, &QTimer::timeout, this, [this] { close(); });
        // An answer went out: the next request's time starts.
        connect(socket, &QIODevice::bytesWritten, this, [this] {
            if (counted()) {
                timer_.start();
            }
        });
        // Gone, though QHttpServer keeps the socket until the answer it is
        // making is done.
        connect(socket, &QAbstractSocket::disconnected, this, [this] { leave(); });
        timer_.start();
        state_->open.push_back(this);
    }

    ~Guard() override { leave(); }

    Guard(const Guard&) = delete;
    Guard& operator=(const Guard&) = delete;

    [[nodiscard]] const QString& address() const { return address_; }
    [[nodiscard]] quint16 port() const { return port_; }

    /// No longer an HTTP connection.
    void leave()
    {
        timer_.stop();
        std::erase(state_->open, this);
    }

    void hold() { timer_.stop(); }

    void close()
    {
        leave();
        socket_->abort();
    }

private:
    [[nodiscard]] bool counted() const
    {
        return std::find(state_->open.begin(), state_->open.end(), this) != state_->open.end();
    }

    QTcpSocket* socket_;
    QString address_;
    quint16 port_;
    std::shared_ptr<Listener::State> state_;
    QTimer timer_;
};

} // namespace

Guard* Listener::State::find(const QHostAddress& address, quint16 port) const
{
    const QString key = http::address_key(address);
    const auto it = std::find_if(open.begin(), open.end(), [&](const Guard* g) {
        return g->port() == port && g->address() == key;
    });
    return it == open.end() ? nullptr : *it;
}

bool Listener::State::make_room(const QString& address)
{
    std::map<QString, int> held;
    for (const Guard* g : open) {
        ++held[g->address()];
    }
    const int mine = held[address];
    if (mine >= limits.connections_per_address) {
        return false;
    }
    if (static_cast<int>(open.size()) < limits.connections) {
        return true;
    }
    const auto most = std::max_element(held.begin(), held.end(), [](const auto& a, const auto& b) {
        return a.second < b.second;
    });
    if (mine + 1 >= most->second) {
        return false;
    }
    // open is oldest first.
    const auto oldest = std::find_if(open.begin(), open.end(), [&](const Guard* g) {
        return g->address() == most->first;
    });
    (*oldest)->close();
    return true;
}

Listener::Listener(const Limits& limits,
                   std::function<bool(const QHostAddress&)> admits,
                   QObject* parent)
    : QTcpServer(parent)
    , state_(std::make_shared<State>())
    , admits_(std::move(admits))
{
    state_->limits = limits;
    // macOS resets a connection that finds the queue full; Linux has it wait.
    setListenBacklogSize(limits.connections);
    // Devices on the network connect straight here. Left to Qt, listening on
    // any address asks for the system's proxy settings, which on Windows can
    // start WinHTTP's proxy detection for nothing.
    setProxy(QNetworkProxy::NoProxy);
}

Listener::~Listener()
{
    // QTcpServer's own destructor deletes the connections not yet taken;
    // their guards find the state they share.
    close();
}

void Listener::hand_over(const QHostAddress& address, quint16 port)
{
    if (Guard* g = state_->find(address, port)) {
        g->leave();
    }
}

void Listener::answering(const QHostAddress& address, quint16 port)
{
    if (Guard* g = state_->find(address, port)) {
        g->hold();
    }
}

void Listener::incomingConnection(qintptr descriptor)
{
    auto* socket = new QTcpSocket(this);
    if (!socket->setSocketDescriptor(descriptor)) {
        delete socket;
        return;
    }
    const QHostAddress peer = socket->peerAddress();
    QString address = http::address_key(peer);
    if (!admits_(peer) || !state_->make_room(address)) {
        // Closed before any of it is read.
        socket->abort();
        delete socket;
        return;
    }
    // QHttpServer keeps a request's bytes in the socket until the request is
    // whole; past this the socket reads no more of them.
    socket->setReadBufferSize(state_->limits.request_bytes);
    new Guard(socket, std::move(address), state_);
    addPendingConnection(socket);
}

} // namespace seventhslide::remote
