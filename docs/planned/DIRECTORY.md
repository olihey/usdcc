# Studio directory (plan)

The asset server's users, with their rights, become the studio's list of who may do what: submit
to a render queue, send on a hub room's `notify` channel, host a room through the relay, join a
hub room. A user's peer key is tied to their user, so a queue or the hub knows that the key it
sees is Anna's and what Anna may do, without a list of fingerprints kept by hand on each machine.
Builds on [ASSET_SERVER.md](../in-progress/ASSET_SERVER.md) §12 and [ASSET_SERVER_WEB.md](../done/ASSET_SERVER_WEB.md)
§5.4 (users, tokens, rights), [PEERS.md](../done/PEERS.md) §4 and §6 (identity, who may join),
[RENDER_NODE.md](../in-progress/RENDER_NODE.md) §4.4 and §4.5 (the queue, its trust and its page).

**Status:** planned 2026-12-18. **Nothing is built.** Everything here is a proposal, and §13 has
the questions still open. "Checked" means read in this repository's code on that day.

## 1. Decisions

- **The asset server says who may do what; it doesn't become a login service.** It holds no
  passwords and issues no OIDC tokens. Signing in stays a token of the asset server's, and becomes
  [ACCOUNTS.md](ACCOUNTS.md)'s single sign-on when that is built. The directory is the same either
  way: a sign-in says who someone is, the directory what they may.
- **A peer key belongs to one user.** usdcc registers its key with a server it has a login for,
  and proves it holds the key by signing (§4). A key is listed under one user only.
- **Rights on more than libraries.** A right is on a *resource*: `library:<name>`, `queue:<name>`,
  `room:<name>`, `relay` (§3). Libraries keep the rights they have.
- **Groups,** so a right is given to "artists" once and not to each artist.
- **Services ask; they aren't told.** A queue, the hub or the relay fetches the directory of its
  own resource with a service token of its own, keeps it, and asks again (§5). The peer protocol
  doesn't change.
- **Optional, and added to what there is.** A service without `--directory` works as today. With
  it, the directory is added to its `--accept`, `--admin` and sender lists, never in their place.
  A studio without an asset server loses nothing.
- **A user's token never goes to another service.** A token is a login to the asset server. A
  service that takes tokens takes tokens made for it (scoped, §6), and checks them with the asset
  server.
- **The packages stay apart.** `usdcc_peers` imports nothing from `usdcc_assetserver`, and the
  node nothing of it either: they talk over HTTP.

## 2. What there is

*Checked:*

| Part | Who may | Where it's said | What hurts |
|---|---|---|---|
| Asset server | Users with tokens (`uas_…`, only a SHA-256 kept), rights `read`, `write`, `meta`, `labels`, `admin` per library or on `*` | `users.json` in `--state` ([auth.py](../../src/usdcc_assetserver/usdcc_assetserver/auth.py)); its web page and `users` command | Nothing: the model this builds on |
| Render queue | Artists by fingerprint; admins by fingerprint; its web page's actions by one token | `--accept`, `--accept-file`, `--admin`, `--web-token-file`, read at the start only ([queue_command.cpp](../../src/cpp/node/src/queue_command.cpp)) | A list per queue, by hand, on the server's machine, and a restart for each change. With none, every job is refused |
| Hub | Senders on `notify` by fingerprint, per room; its HTTP side by one token | `notifySenders` in its config, `--token-file` ([hub.py](../../src/usdcc_peers/usdcc_peers/hub.py)) | One shared token for every service that posts |
| Relay | Hosts by one token | `--token-file` ([relay.py](../../src/usdcc_peers/usdcc_peers/relay.py)) | Shared, and can't be taken back from one person |
| Peers rooms | The invite secret, asking, "always allow" by fingerprint, a password | `HostOptions` ([room.h](../../src/cpp/peers/include/usdcc/peers/room.h)) | A name is what each peer calls itself |
| Studio config, packs | Anyone | [STUDIO_CONFIG.md](../done/STUDIO_CONFIG.md) §11 | ACCOUNTS.md §7 plans a login |

- **`GET /api/v1`** already answers who a token is: the user, whether they run the server, and
  their rights per library ([files.py](../../src/usdcc_assetserver/usdcc_assetserver/api/files.py)).
- **A peer's key is Ed25519,** and the handshake proves it: each side signs the session's keys
  with it ([PEERS_PROTOCOL.md](../PEERS_PROTOCOL.md) §3). So the fingerprint a host sees is one the
  other side holds, and the same key can sign a challenge for §4.
- **The queue's checks are callbacks** (`queueOptions.accepts`, `isAdmin`), so a list that changes
  while it runs needs no change to the queue itself.

## 3. Resources and rights

| Resource | Rights | Replaces |
|---|---|---|
| `library:<name>`, or `<name>` as today | `read`, `write`, `meta`, `labels`, `admin` | Nothing: as it is |
| `queue:<name>` | `submit`; `admin` (anyone's jobs: cancel, retry, remove, pause a node) | `--accept`, `--admin` |
| `room:<name>` | `join`; `notify` (send on the room's `notify` channel) | The invite secret for those listed, `notifySenders` |
| `relay` | `host` | The relay's shared token |
| `*` | As today: every library. `admin` on `*` runs the server and the directory | |

- **`<name>` is the service's own name for it:** the queue's `--host-room`, the hub's room name.
  Two queues of one name on two machines are one resource: give them different names.
- **`serve` on a resource** is a service's right to read its directory and check tokens for it
  (§5, §6). A user with it is a service account.
- **`*` doesn't reach the new kinds.** `admin` on `*` may give every right, but doesn't submit to
  every queue by itself, so the server's administrator isn't every queue's.

### 3.1 The file

`users.json` version 2:

```json
{"format": "usdcc-assetserver-users", "version": 2,
 "groups": {
   "artists": {"rights": {"library:show": ["read", "write"], "queue:all": ["submit"],
                          "room:usdcc": ["join"]}},
   "leads":   {"rights": {"queue:all": ["admin"]}}
 },
 "users": {
   "anna": {"tokens": [{"id": "…", "sha256": "…", "made": "…", "note": "laptop"}],
            "keys":   [{"fingerprint": "abcdefgh…", "publicKey": "…", "note": "workstation",
                        "added": "2026-12-18T10:00:00Z", "proved": true}],
            "groups": ["artists"],
            "rights": {"library:anna-wip": ["admin"]}},
   "queue-all": {"tokens": [{"id": "…", "sha256": "…", "made": "…", "note": "the queue's service token"}],
                 "keys": [{"fingerprint": "…", "proved": false, "note": "added by hand"}],
                 "rights": {"queue:all": ["serve"]}}
 }}
```

- **A user's rights** are their own and their groups', together. Nothing takes a right away.
- **A version 1 file** is read as it is: `libraries` is `rights` on `library:` resources. It is
  written as version 2 at the first change that needs it (a key, a group, a new kind), and not
  before, so an older server goes on reading a file nobody has changed.
- **An older server** refuses a version 2 file with `BadUsers`, naming the version. Said in the
  release notes.
- **A key added by hand** (§4.1) is `"proved": false`, and listed as such.

## 4. A key for a user

1. `POST /api/v1/me/keys/challenge` gives a random challenge, good for two minutes.
2. `PUT /api/v1/me/keys/<fingerprint>` with the public key and its signature of
   `"usdcc-directory-key-1"` ‖ the server's URL ‖ the user's name ‖ the challenge.
3. The server checks that the fingerprint is the key's, the signature, and that no other user has
   the key. A key another user has is `409 key_taken`, naming nobody.

- **usdcc does it itself** when a login to an asset server is added or passes **Test**, and the
  Logins tab says so: "This server knows your peers key (abcd-efgh)". A setting turns it off,
  per server.
- **A node** (`usdcc_node serve`, `queue`) does it with `usdcc_node directory register <server>
  --token-file …`, once, for its own key.
- **`DELETE /api/v1/me/keys/<fingerprint>`** takes one off; so does an administrator, for anyone.
- **A test profile's key** is its own, so a test never registers the user's real one.

### 4.1 On the web page

- **Users > a user > Keys:** fingerprint, note, added, proved or not, **Remove**.
- **Add Key…** for an administrator: a fingerprint (and its public key, optional) typed in, for a
  machine nobody can run the command on. Listed as not proved.
- **Groups,** beside Users: a name, its rights, its members.

## 5. The directory

`GET /api/v1/directory/<resource>`, with a token that has `serve` on that resource:

```json
{"resource": "queue:all", "made": "2026-12-18T10:00:00Z",
 "members": [{"user": "anna", "rights": ["submit"], "keys": ["abcdefgh…"]},
             {"user": "ben",  "rights": ["admin", "submit"], "keys": ["…", "…"]}]}
```

- **An `ETag`,** and `304` to `If-None-Match`, so asking every minute costs nothing.
- **Only who has a right there,** and only fingerprints, names and rights. Never a token, a note
  or another resource's rights.
- **Every change of users, groups or keys** is logged with who made it, as today.

### 5.1 In a service

```
usdcc_node queue ... --directory https://assets.example:8443 --directory-token-file queue.token
python -m usdcc_peers.hub ... --directory https://assets.example:8443 --directory-token-file hub.token
```

- **The resource** is the service's: `queue:<host-room name>`, `room:<name>` for each hub room.
  `--directory-resource` names another.
- **Asked at the start and every 60 seconds** (`--directory-every`). An answer replaces the list
  while it runs: a user given `submit` is accepted within a minute, one taken off is refused within
  a minute, with no restart.
- **The last answer is kept** in the service's state folder (`directory.json`, readable by its
  owner only). A service started while the asset server can't be reached uses it, and says how old
  it is. One that never had an answer has its own lists only.
- **Unreachable or refused** (`401`, `403`) is a warning in the log, once, and again when it
  answers. The kept list stays.
- **Together with its own lists:** the queue accepts `--accept` ∪ `submit`, and its admins are
  `--admin` ∪ `admin`. The hub's senders are `notifySenders` ∪ `notify`.
- **Names:** the queue shows a job's submitter by their user, beside the name their usdcc gives,
  and logs both. A peer's own name is what it calls itself; the directory's is what the studio
  calls it.

### 5.2 Rooms

A hub room gets an admission of `directory` (beside `invited`, `ask`, `open`):

- **A joiner whose key has `join`** on `room:<name>` is in, with or without the link's secret.
- **Anyone else** as the room's fallback says: `invited` (the default: the link's secret) or
  `ask`, never `open`.
- **The room's members** show the directory's name with a mark, in the Peers panel too, so a peer
  calling itself "Anna" isn't taken for her.
- **Taken off:** a member whose key loses `join` is removed at the next answer, and the room key
  changes, as when the host removes one (PEERS.md §6).

Rooms hosted by usdcc itself (Host Room…) don't change: they have no service token.

## 6. Tokens for a service

A service's HTTP side today has one token everyone shares: the hub's `/notify`, the relay's hosts,
the queue page's actions.

- **A scoped token:** `POST /users/<name>/tokens` (and **New Token…** on the page) takes
  `"for": ["room:pub"]`. Such a token is refused by the asset server's own API, and is only for
  the resources it names. A token without `for` is a login, as today.
- **`POST /api/v1/directory/check`** with the service's own `serve` token and the token it was
  given answers the user and their rights on that resource, or `no`. It answers only for a token
  scoped to that resource. So a user's own login, pasted into a script that posts to the hub,
  is refused there, and never good for more than it was made for.
- **Kept for 60 seconds** by the service, by the token's SHA-256, so a script posting a hundred
  notifications costs one check.
- **The hub's `/notify` and `/state`** take a scoped token with `notify` on the room, beside
  `--token-file`. The notification says which user sent it.
- **The relay** takes a scoped token with `host` on `relay`, beside `--token-file`. The app keeps
  the relay's token under its own credential, as today; the administrator makes a scoped one per
  person or service, and takes back one without touching the others.

**Not here: a person signing in to the queue's web page.** A browser would need a token made for
that page, which means sending the person to the asset server's page and back: an OIDC login of
our own design, which ACCOUNTS.md §15 rules out. The page keeps its one token
(RENDER_NODE.md §10 item 13) until ACCOUNTS.md is built; then it is an OIDC client, and the
directory maps who signed in to a user.

## 7. With ACCOUNTS.md

- **The directory doesn't change.** A user gets an optional `subject`: the issuer and `sub` of
  their single sign-on. The asset server takes a bearer token from that issuer, checks it against
  the issuer's keys, and is that user.
- **Groups from the login service** (a `groups` claim) may be mapped to the directory's groups, so
  a studio keeps people in one place. Later: §14.
- **Keys are registered the same way,** with the signed-in token instead of a `uas_` one.

## 8. Safety

- **The asset server is now worth more to break into:** whoever is `admin` on `*` decides who may
  submit, join and send. Its administrators should be few, and each change is logged with who.
- **A service trusts its kept list** while the asset server can't be reached: someone taken off
  then keeps their rights until it answers again. The log says how old the list is.
- **A key registered by somebody else** can't be: the signature needs the private key, which stays
  in the OS's store (PEERS.md §4). A key added by hand is the administrator's word, and shown as
  such.
- **A stolen login** can register the thief's key under that user. The page lists keys with when
  they were added; taking back the token and the key ends it.
- **The directory names people:** user names and fingerprints go to every service that may read
  it. Only those with `serve` on the resource, and only who has a right there.
- **Never logged:** tokens, challenges' answers. Fingerprints and user names are.

## 9. The interface

- **Asset Servers > Logins:** a row per asset server login says whether the server knows this
  instance's key, with **Register Key** and **Forget Key**.
- **Render Queue panel:** a job's submitter as the directory names them, when the queue has one.
- **Peers panel:** members with a directory name are marked, with the name on hover (§5.2).
- **The asset server's page:** Keys per user, Groups, scoped tokens (§4.1, §6).

## 10. Phases

| # | What | Done when |
|---|---|---|
| 1 | `users.json` version 2: resources, groups, keys. The API and the page for keys and groups. `/me/keys` with its challenge; usdcc registering on login and **Test**; `usdcc_node directory register` | Anna's usdcc registers its key when her login is added; the page lists it as proved; an administrator adds a node's by hand; a version 1 file is read and left as it is |
| 2 | `/directory/<resource>`, `serve`; the queue's `--directory`, kept list and refresh | A queue with empty `--accept` takes Anna's job once she is in `artists`, refuses it a minute after she is taken out, and takes it again after a restart with the asset server stopped |
| 3 | Rooms: the hub's `--directory`, `notify` from it, the `directory` admission, names in the Peers panel | Anna joins the hub's room without its link; a member calling itself Anna is shown unmarked; Ben sends on `notify` once given the right |
| 4 | Scoped tokens and `/directory/check`; the hub's HTTP side and the relay taking them | A `curl` to `/notify` with a scoped token toasts as that user; the same with Anna's own login is refused; one relay token taken back leaves the others working |
| 5 | ACCOUNTS.md's subjects, when it is built | A user signed in through Keycloak is that user in the directory |

Phase 1 needs nothing of the rest. Phase 2 is the one wanted first: a queue's accept file is a
list kept by hand on the server today.

## 11. Testing

- **The asset server:** the version 1 file read and not rewritten; version 2's groups and rights
  together; a challenge signed by the wrong key, an old one, one for another user or server; a key
  another user has; `serve` needed for a directory, and only its resource's members in it; the
  `ETag`; a scoped token refused by the API and answered by `check` only for its resource; an
  unscoped one refused by `check`.
- **The node:** the queue's list replaced while it runs; the kept list used when the server is
  down and with its age logged; `--accept` still working beside it; a refused token warning once.
- **The hub:** the `directory` admission, a member removed and the room key changed when its
  right goes, `notify` from the directory, `/notify` with a scoped token.
- **The app,** under a test profile: registering its key on **Test**, the setting that stops it,
  the Logins tab's row, names marked in the Peers panel.
- **End to end:** the server on RustFS, a queue and a node in the Linux build of CI, as the
  asset server's own test against the real server is.

## 12. Where it goes

| Part | Where |
|---|---|
| Users, groups, keys, directory, check | `usdcc_assetserver`: `auth.py`, `api/users.py`, a new `api/directory.py`, the page's admin |
| Asking and keeping the list (Python) | `usdcc_peers`, a small `directory.py`, for the hub and the relay |
| Asking and keeping the list (C++) | `usdcc_node`, beside `queue_command.cpp`, through the library's HTTP client |
| Registering a key | The app's Logins tab; `usdcc_assets` for the request, with the peers identity signing |

## 13. Open questions

| # | Question | Proposed |
|---|---|---|
| 1 | Which services first? | The render queue (phase 2), then the hub, then the relay |
| 2 | Groups from the start, or rights per user first? | From the start: with queues and rooms, rights per user grow too fast |
| 3 | Is the asset server's token enough of a sign-in until ACCOUNTS.md? | Yes. Passwords on the asset server would bring resets, hashing and second factors, which a login service does better |
| 4 | Register the key without asking? | Yes, said in the Logins tab, with a setting per server to stop it. A studio's server knowing a public key gives nothing away |
| 5 | May an administrator of one queue (`admin` on `queue:x`) give its rights? | Not at first: only `admin` on `*`, as for users today (ASSET_SERVER_WEB.md §8 item 1) |
| 6 | Pull every minute, or the asset server's events (ASSET_SERVER.md §8.2) when they exist? | Pull first. Events later, as a hint to ask now; the pull stays for when one is missed |
| 7 | Should a hub room drop the invite secret when it has a directory? | No: `directory` with `invited` behind it, so a guest with a link still gets in |

## 14. Later

- **Signed statements instead of asking:** the asset server signs "this key is Anna's and may
  submit to `queue:all` until T", the peer shows it when joining, and the service checks it with
  the server's public key, with no call. Works offline, but changes the peer protocol and needs
  renewal. Only if pulling falls short.
- **Groups from a login service** (§7).
- **A library's administrator** giving rights in that library only.
- **The studio config and packs** served by the asset server behind a scoped token, as a source
  (ACCOUNTS.md §7).

## 15. Not planned

- **Passwords on the asset server,** and a login page of its own.
- **The asset server as an OIDC provider,** or any token service of our own design (ACCOUNTS.md
  §15).
- **A user's own login accepted by another service.** Only tokens scoped to it (§6).
- **Directory rights for rooms hosted by usdcc itself:** they keep the invite secret, asking and
  "always allow".
