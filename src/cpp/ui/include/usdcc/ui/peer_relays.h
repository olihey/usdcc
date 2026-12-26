#pragma once

// The relays of Settings > Peers (docs/done/PEERS.md §5.4, §14.6): the ones a room can be hosted
// through, each a studio's or the user's own. Joining needs none of them: an invite link
// carries its relay's URL.
//
// Where they are kept: the first in Peers/relayUrl and Peers/relayToken, which were the
// one relay there was and are what a studio config sets or locks (docs/done/STUDIO_CONFIG.md
// §5), with its name in Peers/relayName; the others in Peers/relays, as JSON. All four are
// hidden settings: the relays' editor (peer_relays_dialog.h) edits them.

#include "usdcc/core/export.h"
#include "usdcc/core/settings.h"

#include <QJsonObject>
#include <QList>
#include <QString>

#include <optional>
#include <string>

namespace usdcc::ui {

struct PeerRelay {
    // What Host Room and scripts call it. No two have the same, whatever the case.
    QString name;
    QString url;    // ws:// or wss://
    QString token;  // What it asks of a host; empty if nothing
    // Kept in Peers/relayUrl and Peers/relayToken rather than in the list.
    bool legacy = false;
    // legacy: the studio config whose it is (a lock, or a default the user left); empty
    // for the user's own.
    QString setBy;
    // legacy: what a studio config locks, and so can't be edited.
    bool nameLocked = false;
    bool urlLocked = false;
    bool tokenLocked = false;
    // What else its entry of Peers/relays says, kept when the list is written again.
    QJsonObject more;

    // host[:port], as the log names it; the URL as it is when it has none.
    USDCC_UI_API QString host() const;
    // A ws:// or wss:// URL with a host.
    USDCC_UI_API bool usable() const;
};

// In order: the one of the old settings, if it has a URL, then the list's. Empty before
// the settings are defined.
USDCC_UI_API QList<PeerRelay> peerRelays();
// Stores them: a `legacy` one (the first, if any) in the old settings, the others in the
// list. Without a legacy one, the old settings are emptied. Why not, or empty: a name
// missing or twice, a URL missing, or something a studio config locks would change.
USDCC_UI_API QString setPeerRelays(const QList<PeerRelay>& relays);
// A studio config locks the list: no relay can be added to it or taken off.
USDCC_UI_API bool peerRelaysLocked();
// The relay of that name, whatever the case; the first for an empty name. Nothing, with
// why in `error`, when there is none or its URL isn't a relay's.
USDCC_UI_API std::optional<PeerRelay> peerRelayFor(const QString& name, QString* error = nullptr);

// SettingDefinition::refuses of Peers/relays: why a text isn't a list of relays.
USDCC_UI_API std::string peerRelaysRefused(const core::SettingValue& value);

}  // namespace usdcc::ui
