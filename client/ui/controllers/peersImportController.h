#ifndef PEERSIMPORTCONTROLLER_H
#define PEERSIMPORTCONTROLLER_H

#include <QHash>
#include <QSet>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPair>
#include <QSharedPointer>
#include <QString>
#include <QVector>

#include <memory>

class ServersModel;
class Settings;

namespace frkn::peers
{
struct PoolCard;
} // namespace frkn::peers

// Peers plane → server list.
//
// One row per pool: the api hands out one card per protocol
// (`<shard>:<pool>:<proto>`), and the list shows a single row per (env, pool) —
// the shard id is the env — with the protocol as a property of that row. The
// row is shaped exactly like a gateway config row, so the list, the flags, the
// pool grouping and the whole connect path keep working unchanged; the concrete
// card of the selected protocol stays in `peerCardId` (that is what
// POST /v1/peers receives) while every protocol of the pool travels in
// `peerVariants`, so the selector can switch the row in place.
//
// The difference from v1 is where the config comes from: the api hands out an
// address and a card, the device builds the tunnel itself (PeerConfigBuilder)
// and keeps the result in the row — that cached config is what allows the next
// connect to happen without the api.
//
// Nothing here blocks the UI thread: the network work runs in QtConcurrent and
// the model is touched back on the GUI thread.
class PeersImportController : public QObject
{
    Q_OBJECT

public:
    PeersImportController(QSharedPointer<ServersModel> serversModel, std::shared_ptr<Settings> settings,
                          QObject *parent = nullptr);

    // Rebuild the peer rows of `subscriptionId` from `POST /v1/locations`.
    // Rows whose card the api no longer offers are dropped; the others keep
    // their cached tunnel.
    //
    // `provision` runs one batched `POST /v1/peers/prepare` after the rows are
    // in place, so an imported subscription has a dialable config per pool
    // before the first connect. It is off for the startup/periodic reload: the
    // owner does not want api work on every app open, and an existing row
    // refreshes its own pool on connect (see ensureTunnelForRow).
    Q_INVOKABLE void refreshCards(const QString &subscriptionId, bool provision = false);

    // True when the last `refreshCards` of this subscription returned at least
    // one v2 card (persisted across launches). The client only works on the v2
    // card plane; the mark is what auto-select and the connect path read to
    // tell a card subscription from a manual import.
    bool hasV2Cards(const QString &subscriptionId) const;

    // Is the subscription suspended (spent quota / expired term) rather than
    // simply being an old v1 one? A revoke takes the grant away, so the card
    // count cannot tell those apart — this flag can, and it keeps the legacy
    // fetch from running for a subscription that has nothing to serve.
    bool isSuspended(const QString &subscriptionId) const { return m_suspended.contains(subscriptionId); }

    // Standard share link of the card behind a row (`hysteria2://…`, `vless://…`),
    // for another client that speaks the protocol natively.
    //
    // Empty for a peer card: its config is a WireGuard/AmneziaWG INI and the
    // row already offers it as a file. The UI uses the emptiness to decide
    // between «Connection Link» and «Configuration Files».
    Q_INVOKABLE QString connectionLinkForRow(const int serverIndex) const;

    // Reload one peers card: the cached tunnel config may be stale or plain
    // wrong, and dropping it is the only way to get a fresh one without
    // deleting the whole subscription. The card list is then re-read from
    // POST /v1/locations and the tunnel is rebuilt on the next connect.
    // A v1 config row has no card id — callers must keep it on the v1 path.
    Q_INVOKABLE void reloadCard(const int serverIndex);

    // True when the row already holds a tunnel config and the connect may go
    // straight to the dial. Otherwise the peer is created in the background and
    // `tunnelReady` is emitted for this row.
    bool ensureTunnelForRow(const int serverIndex);

    // Re-provision one pool of the row (the active variant) and invalidate what
    // the row cached. Used once after a failed handshake — never on a plain
    // connect, which dials whatever is cached without touching the network.
    // Public because the retry decision belongs to ConnectionController: it ends
    // in exactly one signal — `peersReprovisioned` (dial again once) or
    // `peersReprovisionFailed` (report the original error, no loop here).
    bool reprovisionPeerRow(const int serverIndex, bool afterFailure);

    // Re-announce the row's tunnel to the nodes of its pool (`POST /v1/peers/resync`).
    //
    // A failed handshake usually means the node that must serve the tunnel never
    // applied the announcement: the api has the row and the client has the
    // config, so nothing needs allocating — the message has to be repeated.
    // `prepare` cannot do that (for a live peer it only returns the stored row),
    // which is why this call exists.
    //
    // Ends in exactly one signal: `peersResynced` (the api re-sent at least one
    // tunnel — dial again) or `peersResyncEmpty` (nothing to re-send, or the call
    // failed — the caller falls back to reprovisionPeerRow). Returns false when
    // the request was not even started (not a peer row, no device key).
    bool resyncPeerRow(const int serverIndex);

    // Provision one pool (every protocol card it serves) through a single
    // `POST /v1/peers/prepare` and store each resulting tunnel under its card
    // id, without re-pointing the row at another variant.
    //
    // The speed test calls this when the protocol the user picked has no config
    // yet: a handshake probe is answered only by a node that knows the peer, and
    // one call prepares every protocol card of the pool at once — so picking
    // AWG on a pool that was only ever dialled over hysteria2 becomes testable
    // without the user connecting first.
    Q_INVOKABLE void provisionPool(const QString &subscriptionId, const QString &poolKey);

    // Re-announce the tunnels this key already owns for `poolKey` (empty = every
    // pool of the key). The speed test calls it before probing: a node that never
    // applied the announcement answers nothing, and the pass would print the same
    // "no answer" a blocked path produces.
    Q_INVOKABLE void resyncPool(const QString &subscriptionId, const QString &poolKey = QString());

    // Rebuild the row's cached tunnel config for one of the card's endpoints:
    // every node carries its own server key and AWG obfuscation, so the address
    // failover must switch the whole profile, not just host:port. Returns false
    // when the row is not a peer card or the address is not one of its nodes.
    bool retargetPeerConfig(QJsonObject &row, const QString &host, const int port = 0) const;

    // Drop the subscription from this device and revoke its tunnels on the api.
    //
    // Deleting the rows locally only is what makes users hit the limits: the
    // peer keeps its address and still counts against the three-per-device
    // budget, so after a few unlink/re-link cycles "cannot connect" starts and
    // support gets the tickets. A failed revoke is remembered and retried on the
    // next refresh instead of being lost.
    Q_INVOKABLE void forgetSubscription(const QString &subscriptionId);

signals:
    // `subscriptionId` lets the caller tell which refresh finished (the import
    // flow waits for its own subscription's answer before it reports back).
    void cardsReady(const QString &subscriptionId, int count);
    // `subscriptionId` lets the listener tell a stale id (404: nothing to do)
    // from a real failure on a subscription the user still has.
    void cardsFailed(int httpStatus, const QString &error, const QString &subscriptionId);

    // Completion of reloadCard(). Kept apart from cardsReady/cardsFailed so a
    // manual reload neither shows the "Servers added" banner nor reuses the
    // import messages; `error` is the api/builder text, empty on success.
    void cardReloadFinished(bool success, const QString &error);

    void tunnelReady(int serverIndex);
    void tunnelFailed(int serverIndex, int httpStatus, const QString &error);

    // Completion of provisionPool(): `ok` is false with the api/builder text when
    // no card of the pool could be prepared. Emitted from that call only.
    void poolProvisioned(const QString &subscriptionId, const QString &poolKey, bool ok, const QString &error);

    // Completion of resyncPool(): `published` is how many tunnels the api
    // re-announced (0 = nothing to re-send, or the request failed). Emitted from
    // that call only.
    void poolResynced(const QString &subscriptionId, const QString &poolKey, int published);

    // The row's pool was re-provisioned after a failed connect: the caller dials
    // the row again, once. Emitted only from reprovisionPeerRow().
    void peersReprovisioned(int serverIndex);
    // The same attempt failed again — report the original error, no further
    // retries (`ok` is false only for the reprovision request itself).
    void peersReprovisionFailed(int serverIndex, const QString &error);
    // The api re-announced the row's tunnel (see resyncPeerRow): the caller dials
    // the row again, once.
    void peersResynced(int serverIndex);
    // Nothing was re-announced — no live tunnel for this key, or the request
    // failed. The caller falls back to a fresh provision; this is not an error
    // the user sees.
    void peersResyncEmpty(int serverIndex);

private:
    // Cards the api handed out per subscription on the last refresh. `> 0`
    // means the subscription is served on the v2 plane (see hasV2Cards).
    QHash<QString, int> m_cardsPerSubscription;

    // Subscriptions whose grant is gone because the quota is spent or the term
    // has expired (see isSuspended).
    QSet<QString> m_suspended;

    void buildCardRows(const QString &subscriptionId, bool manualReload = false, bool provision = false);
    void createTunnel(const int serverIndex);
    // Cards whose `POST /v1/peers` (or local build) is running right now. The
    // connect path is re-entrant, and without this set every re-entry asked the
    // api for a tunnel it had already created.
    QSet<QString> m_tunnelsInFlight;
    // One batched `POST /v1/peers/prepare` for every pool of the subscription:
    // what an import/manual refresh runs once, storing each `prepared[].config`
    // under its card id (same shape a single-peer connect stores).
    void provisionPeerConfigs(const QString &subscriptionId);
    // Connect-time check of a `client_config` row: the config is a function of
    // the card's payload, so a container built from an older payload is
    // rebuilt locally (no api, no peer slot) before the dial.
    bool ensureClientConfigTunnel(const int serverIndex, const QJsonObject &row, const frkn::peers::PoolCard &card);
    // Connect-time re-render of a peer card whose dial parameters (the
    // obfuscation profile above all) moved under a stable card id. Keeps the
    // device keys and the assigned address: no api call, no new peer slot.
    bool rebuildPeerConfigIfChanged(const int serverIndex, const QJsonObject &row, const frkn::peers::PoolCard &card);

    // (subscription_id, peer_id) pairs whose revocation must reach the api.
    void revokePeers(const QVector<QPair<QString, QString>> &peers);
    void queueRevokes(const QVector<QPair<QString, QString>> &peers);
    void flushQueuedRevokes();
    static QString peerIdOfRow(const QJsonObject &row);

    QSharedPointer<ServersModel> m_serversModel;
    std::shared_ptr<Settings> m_settings;
};

#endif // PEERSIMPORTCONTROLLER_H
