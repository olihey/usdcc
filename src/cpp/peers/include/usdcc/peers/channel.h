#pragma once

#include "usdcc/peers/export.h"
#include "usdcc/peers/types.h"

#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>

#include <functional>

namespace usdcc::peers {

class Room;

// A named stream of messages in a room (docs/done/PEERS.md §7.1), from Room::channel(). It
// receives only once opened: a member that hasn't opened a channel ignores it.
//
// On the host, the channel also says who may send on it and whether guests reach it.
// The host enforces both, for every member, whatever the member's own channel says.
class USDCC_PEERS_API Channel : public QObject {
    Q_OBJECT

public:
    ~Channel() override;

    QString name() const;
    Delivery delivery() const;
    Room* room() const;

    // To everyone, or to one member. On a Direct channel, no one named means the
    // host. Before the room is open, messages wait and go out once it is.
    void send(const QString& type, const QJsonObject& body = {}, const QByteArray& bytes = {},
              const PeerId& to = {});
    // The host's: to these members only, as one message to everyone would go: sealed once
    // for all of them (one copy through a relay), not numbered, latest only if the channel
    // is. Those it doesn't reach (gone, a guest on a channel closed to guests) are skipped.
    // For a stream that differs between members, such as a viewport broadcast's video and
    // pictures (docs/done/VIEWPORT_BROADCAST.md §11.9).
    void sendToMany(const QString& type, const QJsonObject& body, const QByteArray& bytes, const QList<PeerId>& to);

    // The host's rules for this channel. On a member that only joined, they change
    // nothing: the host's own channel decides.
    // To one member only, sealed for its key (docs/done/PEERS.md §6.2): the host passes it on but
    // can't read it. It arrives as `type` with Message::sealed set. False, and nothing
    // sent, for a member without a key (a guest, or one whose host is older).
    bool sendPrivate(const QString& type, const QJsonObject& body, const PeerId& to);

    void setSenders(Senders senders);
    void setNamedSenders(const QList<PeerId>& peers);  // Also sets Senders::Named
    Senders senders() const;
    QList<PeerId> namedSenders() const;
    // Guests reach only the channels opened to them (docs/done/PEERS.md §6.1): off by default.
    void setOpenToGuests(bool open);
    bool isOpenToGuests() const;
    // Whether the host lets `peer` send here.
    bool maySend(const Peer& peer) const;

    // The host's: when a map isn't enough (docs/done/PEERS.md §7.2), what a joiner gets first on
    // this channel, as a message of type "snapshot" to it alone, before the messages
    // that follow. Also for a peer that reconnected too late to catch up.
    struct Snapshot {
        QJsonObject body;
        QByteArray bytes;
    };
    void setSnapshotProvider(std::function<Snapshot()> provider) { m_snapshot = std::move(provider); }
    bool hasSnapshotProvider() const { return bool(m_snapshot); }

Q_SIGNALS:
    void received(const usdcc::peers::Message& message);
    // The host refused something this member sent here: not allowed, not open to
    // guests, nobody of that id.
    void refused(const QString& type, const QString& reason);

private:
    friend class Room;
    Channel(Room* room, const QString& name, Delivery delivery);

    Room* m_room;
    QString m_name;
    Delivery m_delivery;
    Senders m_senders = Senders::Everyone;
    QList<PeerId> m_namedSenders;
    bool m_openToGuests = false;
    std::function<Snapshot()> m_snapshot;
};

}  // namespace usdcc::peers
