# Accounts (plan)

One sign-in per studio, in the browser, at the studio's own login page. The studio's servers get
their credentials from it: a WebDAV token, temporary S3 keys, access to a hosted studio config and
to hosted plugin packs. Several accounts are signed in at once, one per studio, beside the saved
logins there are today. Builds on [ASSET_SOURCES.md](../in-progress/ASSET_SOURCES.md) (sources, aliases and
logins per source; this is its phase 6), [REMOTE_ASSETS.md](../in-progress/REMOTE_ASSETS.md) §8 (credentials and
the HTTP client) and [STUDIO_CONFIG.md](../done/STUDIO_CONFIG.md) (a config from a URL).

**Status:** planned 2026-11-29. **Nothing is built.** Decided by the user that day: logins get an
account layer, and saved logins stay (§1, first item). Everything else is a proposal, and §14 has
the questions still open. "Checked" means read in this repository's code; what is said about
login services (OIDC, Keycloak, Entra, AWS's and MinIO's STS) is from their specifications and
*not tried*: §11 phase 2 is the spike that tries it.

## 1. Decisions

- **An account is one sign-in; a credential is what a server is sent.** A credential id is either
  *saved* (a password, token or key pair in the system's store, as today) or *derived* from an
  account. Servers without single sign-on keep their saved logins.
- **A file describes an account, and never holds a secret** (ASSET_SOURCES.md §6): the login
  service's address and a public client id. There is no client secret (§9).
- **An account belongs to a source,** as a login does: `studio-a/sso`. A source can only use its
  own accounts, and an account's tokens only go to that source's servers.
- **The user can add accounts of their own,** in the personal file, with bare ids.
- **Signing in is always asked for,** by a click, in the system's browser, with the login
  service's host shown first. Never from a resolver's thread, and never by itself.
- **The refresh token is in the system's store. Access tokens and derived keys are in memory
  only,** and are renewed before they expire.
- **Renewal is in `usdcc_assets`,** which has no Qt, so `usdcat` with a protocol plugin and
  `usdcc_node` renew as the app does. Only the browser sign-in is the app's.
- **Environment variables still work** for a derived credential, for farms and CI.

## 2. What there is

*Checked:*

- **A login is looked up by its credential id:** the host's callback, then the system's store,
  then `USDCC_ASSETS_<ID>_USER`, `_PASSWORD` and `_TOKEN` (`credentialFor()`,
  [credentials.cpp](../../src/cpp/assets/src/credentials.cpp)).
- **The HTTP client sends** Basic, a bearer token, or an AWS signature
  ([http_client.cpp](../../src/cpp/assets/src/http_client.cpp)). A 401 or 403 is "not allowed":
  nothing is asked again, and nothing retries.
- **`Credential::expires`** is only set by AWS's own lookup, which reads its temporary keys again
  300 seconds before they expire ([aws_credentials.cpp](../../src/plugins/s3/src/aws_credentials.cpp)).
  That file also runs a profile's `credential_process`, a command that prints keys as JSON.
- **A studio config from a URL** is fetched with no login
  ([studio_config.cpp](../../src/cpp/assets/src/studio_config.cpp); STUDIO_CONFIG.md §11). An asset
  servers file from a URL has one, `<alias>/@source`.
- **Plugin packs** are downloaded by the app through Qt (`QNetworkAccessManager` with the system's
  proxy, [app_packs.cpp](../../src/cpp/app/src/app_packs.cpp),
  [pack_installer.cpp](../../src/cpp/app/src/pack_installer.cpp)), from GitHub or `USDCC_PACKS_URL`, with
  no login. Saved logins never reach those requests.
- **A web host gets its credential id** from `"http": { "hosts": … }` in an asset servers file
  ([config.cpp](../../src/cpp/assets/src/config.cpp)).
- **The cache has a lock between processes,** a folder beside the file (`DownloadLock`,
  [disk_cache.cpp](../../src/cpp/assets/src/disk_cache.cpp)).
- **Nothing describes a credential:** the login form guesses its fields from the server's protocol.

Not built, and planned here: credential descriptions, a login service, renewal, and a login for
anything that isn't an asset server ([ASSET_SOURCES.md](../in-progress/ASSET_SOURCES.md) §6; STUDIO_CONFIG.md §14;
[PLUGIN_REGISTRY.md](PLUGIN_REGISTRY.md) §11 item 6).

## 3. The file

In an asset servers file, and in a studio config (§7):

```json
{
  "accounts": {
    "sso": { "kind": "oidc", "label": "Studio A",
             "issuer": "https://login.studio-a.example/realms/main",
             "clientId": "usdcc", "scopes": ["openid", "offline_access"],
             "help": "https://wiki.studio-a.example/usdcc-access" }
  },
  "credentials": {
    "dav": { "account": "sso" },
    "s3":  { "account": "sso", "kind": "s3-web-identity",
             "role": "arn:aws:iam::123456789012:role/artists" },
    "nas": { "kind": "password", "label": "Old NAS", "help": "https://wiki.studio-a.example/nas" }
  }
}
```

**`accounts`:**

| Key | Meaning |
|---|---|
| `kind` | `oidc`, or `command` (§8) |
| `label` | What people read: "Sign in to Studio A". None: the source's label |
| `issuer` | The login service, `https://`. Its endpoints are read from `<issuer>/.well-known/openid-configuration` |
| `clientId` | The public client usdcc is registered as there |
| `scopes` | What to ask for. None: `openid` and `offline_access`, which most services need before they give a refresh token |
| `help` | A page that says how to get access. Opens only on a click |

**`credentials`**, by the ids servers and web hosts already name:

| Key | Meaning |
|---|---|
| `account` | The account it is derived from. None: a saved login |
| `kind` | Saved: `password`, `token` or `s3`, which decides the login form's fields. Derived: `bearer` (the default), or `s3-web-identity` (§6) |
| `label`, `help` | For the login form and the Logins tab |

- **A credential id nothing describes** is a saved login, as today.
- **An older usdcc** keeps both keys and ignores them, as it does `sources` and `mixed`
  (ASSET_SOURCES.md §3). It then asks for a saved login under a derived id, which it won't find.
- **A mistake** (an account that isn't defined, a kind usdcc doesn't know) is a problem of that
  credential only: its servers answer "not allowed", naming it.

## 4. Several at once

| Thing | Name | Where it is kept |
|---|---|---|
| A studio's account | `studio-a/sso` | The refresh token in the system's store, as `studio-a/@account/sso` |
| The user's own | `sso` | `@account/sso` |
| A credential derived from one | `studio-a/dav` | In memory |
| A saved login | `studio-a/nas` | The system's store, as today |

- **Qualified as they are loaded,** with servers, environments and credential ids (`mergeSources()`).
  A credential can only name an account of its own source: a `/` in the name is refused.
- **Who is sent what:**
  - The refresh token goes to the login service's token endpoint, and nowhere else.
  - A derived token goes to the servers, mirrors and web hosts of its source that name that
    credential. Redirects to another host go without it, as today.
  - Never to peers, never in a session, a context, a job or the log.
- **The risk accepted** is ASSET_SOURCES.md §5's: a studio's changed or broken-into file can send
  that studio's tokens to another server, never another studio's or a personal one. A derived
  token is short-lived, which a saved password isn't.
- **A changed `issuer` or `clientId` signs the account out.** What it was signed in to is kept
  beside the refresh token (§5), so a changed file can't have an old refresh token sent to a new
  address.
- **Removing a source** offers to sign out of its accounts, with its logins.

## 5. Signing in, and renewal

**Signing in** (the app):

1. The user clicks **Sign In…**. The form names the account, the source and the login service's
   host, as "Opens login.studio-a.example in your browser".
2. usdcc listens on `127.0.0.1`, on a port the system gives it, and opens the service's login
   page in the system's browser (`QDesktopServices`), with a PKCE challenge and a random `state`.
3. The browser comes back to that port with a code. usdcc takes one request, checks the `state`,
   answers with a page that says the tab can be closed, and stops listening.
4. The code is exchanged for tokens, through the library's HTTP client.
5. The refresh token goes into the store, the access token into memory. The name signed in as
   (the ID token's `preferred_username`, `email` or `name`) is shown in the Logins tab.

- **Cancel,** closing the form, or five minutes without an answer ends it.
- **Without a browser on this machine** (a remote session, a node): the device flow instead. usdcc
  shows an address and a short code to type on any other device, and asks the service until it is
  done. In the app it is **Sign In on Another Device…**; on a node, `usdcc_node login` (§8).
- **`https://` only,** for the issuer and every endpoint it names. Tests use a login service on
  127.0.0.1, let through as `allowLoopbackSources()` does for sources.

**What is kept:**

- **The system's store:** the refresh token, as a token of `<alias>/@account/<id>`.
- **`accounts.json`** in the user's data folder, no secret in it: per account its issuer, client
  id, token endpoint, the name signed in as and when.
- **Memory:** access tokens, ID tokens and derived keys, with when they expire.

**Renewal** (`usdcc_assets`):

- **`credentialFor()`** of a derived id gives the account's token. One that expires within 300
  seconds is renewed first, as AWS's keys are.
- **A 401** on a request sent with a derived token renews once and sends the request again. A
  second 401 is "not allowed", naming the credential and its account.
- **One at a time, across processes.** A login service may give a new refresh token with each
  renewal and refuse the old one, so two processes renewing with the same one would sign each
  other out. Renewal takes a lock (a folder, as the cache's), reads the refresh token from the
  store again, renews, writes the new one, and lets go.
- **Each process renews for itself:** a `usdcat` run costs one request to the login service. Its
  endpoints are cached in `accounts.json`.
- **A refused renewal** (the refresh token expired or was revoked) leaves the account in *Sign in
  again*. The refresh token is removed; nothing is asked on that thread.
- **Offline** (REMOTE_ASSETS.md §7), nothing is renewed: the cache needs no login.

**When a sign-in is needed.** A resolver thread can't ask (REMOTE_ASSETS.md §10). So:

- the server answers "not allowed", and the Log names the credential and the account;
- the app shows one toast per account, "Studio A needs you to sign in", with **Sign In…**;
- the status bar's environment button shows a mark while an account the current stage's
  environment uses isn't signed in;
- the asset picker's **Log In as…** becomes **Sign In…** for a derived credential.

**Signing out** removes the refresh token and what is in memory, and tells the login service's
revocation endpoint when it has one. Failing that is not an error.

## 6. What a server is sent

| Kind | What is sent | For |
|---|---|---|
| `bearer` | `Authorization: Bearer <access token>` | WebDAV and plain HTTP behind a login service, a config's or a pack's URL |
| `s3-web-identity` | Requests signed with temporary keys | S3 |

**`s3-web-identity`.** The account's token is exchanged at STS (`AssumeRoleWithWebIdentity`, a
request that needs no signature) for an access key, a secret and a session token, which the
transport signs with as it does today (`explicitCredential`, `awsSigV4`).

| Key | Meaning |
|---|---|
| `role` | The role to take. AWS needs one; MinIO goes by a claim in the token |
| `sts` | The STS address. None: AWS's for the bucket's region. For MinIO, the server's own |
| `duration` | Seconds the keys are asked for. None: the service's default |

The keys are kept until 300 seconds before they expire, then asked for again.

**The studio has to set its servers up for it.** usdcc sends a token; the server must accept it.
An S3 service does, through STS. A WebDAV server mostly doesn't by itself: Nextcloud needs an app
for it, and Apache or nginx a module or a proxy in front that checks tokens. For a server that
can't, the credential stays a saved login (an app password), beside an account for the rest.

**The HTTP client** needs: `credentialFor()` knowing derived ids, the one retry after a 401, and
nothing else. **A derived token is never sent over plain `http://`,** where a saved login is sent
with a warning.

## 7. Studio configs, packs and registries

**A studio config may define accounts,** in the same `accounts` and `credentials` sections. They
share the alias with its asset servers file (`assets.config`), which is a source under the config's
name (STUDIO_CONFIG.md §7). An id both define is the config's, and a problem of the servers file.

**A protected config.** The config that defines an account can't need it. So the first config is
on the machine, on a share, or served to anyone, and it names the protected ones:

```json
"include": [ { "url": "https://studio-a.example/usdcc/lighting.json", "account": "sso", "required": true } ],
"assets":  { "config": "https://studio-a.example/usdcc/assets.json", "account": "sso" }
```

- **`"credential"`** in its place names a saved login. Either is of the config that has the
  `include`.
- **At the start,** an include with an account is fetched with the saved sign-in, renewed without
  a word. Not signed in:
  - **not required:** the config isn't used, and About says "Not used: sign in to Studio A". The
    app offers the sign-in in a toast once the window is up; the config applies at the next
    start, as configs are read at the start only (STUDIO_CONFIG.md §11).
  - **required:** the app shows the sign-in before its window, and goes on once it's done, or
    doesn't start. `usdcc_node` exits with 1 and names `usdcc_node login`.
- **`USDCC_STUDIO_CONFIG` and `--studio-config` URLs** stay without a login: nothing has said
  yet which account there is.

**Plugin packs.** `USDCC_PACKS_URL` can be a studio's copy (USD_PLUGINS.md §10), which a config's
`env` sets. Its host gets a credential as any web host does, from `"http": { "hosts": … }` in
the studio's servers file, saved or derived. The app's Qt requests get their `Authorization`
header from `credentialFor()` through one helper, sent to that host only. GitHub stays without.

**Plugin registries** are parked ([PLUGIN_REGISTRY.md](PLUGIN_REGISTRY.md)). When they come back,
a registry's URL names a credential the same way.

## 8. Farms and nodes

A node has nobody to sign in. In the order tried for a derived credential:

1. **A signed-in account,** when there is one.
2. **Its own environment variables,** `USDCC_ASSETS_<ID>_TOKEN` (or `_USER` and `_PASSWORD` for S3
   keys): what a farm's launcher sets from its secrets.

**`usdcc_node login [<account>]`** signs in with the device flow (§5) and keeps the refresh
token as the app does, for a workstation used over SSH. `usdcc_node logout` signs out, and
`usdcc_node accounts` lists them and their state, without a secret.

**A `command` account,** for what isn't OIDC (Kerberos, Vault, a studio's own tool):

```json
"accounts": { "farm": { "kind": "command", "command": ["studio-auth", "--print-credential"] } }
```

- The command prints a credential as JSON: `token`, or `user` and `password`, and `expires`; AWS's
  `credential_process` form is read too. It is run when a credential is needed and again before
  that one expires, with the credential's id in `USDCC_CREDENTIAL_ID`, and without a console
  window on Windows.
- **Only from a studio config or the personal file.** In a source the user added it is a problem
  and isn't run: a servers file would otherwise run programs. A studio config already does, with
  its plugins and startup scripts.

**Peers and render jobs.** A peer uses its own accounts; no token is sent to one. A peer that
isn't signed in lists the environment as a problem, so the job goes by bundle (ASSET_SOURCES.md
§10.2).

## 9. Safety

- **A file can name a false login page.** So signing in is only ever on a click, the host is
  shown before the browser opens, and **Add…** of a source lists its accounts' hosts with what
  else comes with it (ASSET_SOURCES.md §10.3).
- **No client secret.** A desktop program can't keep one. A `clientSecret` in a file is ignored,
  and said. A service that insists on one isn't supported at first.
- **PKCE (S256) and `state`,** the listener on 127.0.0.1 only, for one request.
- **Never logged:** tokens, codes, keys. The HTTP trace of REMOTE_ASSETS.md §8 prints headers and
  stays what it is, for looking at a server by hand.
- **Signed is not safe:** a plugin or a script runs with the user's rights and can read what
  usdcc can (PLUGINS.md §3.6).

## 10. The interface

Asset Servers > **Logins** gets the accounts above the logins:

```
Accounts
  Studio A   studio-a/sso   jane@studio-a.example   Signed in        3 servers, 1 config
  Studio B   studio-b/sso                           Sign in again    2 servers
  [Sign In...] [Sign In on Another Device...] [Sign Out]

Logins
  studio-a/nas   password   jane   Saved   server 'nas'
  studio-a/dav   from Studio A's account
```

- **States:** Signed in, Sign in again (a renewal was refused), Not signed in, and Variables (its
  credentials come from the environment).
- **A derived credential** is listed with its account and has no **Change…**. The servers' Login
  column says "Studio A's account".
- **The login form of a saved login** takes its fields, label and help link from the credential's
  description.
- **Help > About > Studio configs** says which config waits for a sign-in.

## 11. Phases

| # | What | Done when |
|---|---|---|
| 1 | Credential descriptions (`kind`, `label`, `help`). A saved login for an `include` and for a pack's host, with the helper for Qt requests | A config and a pack behind Basic and a token load with a saved login, and the form shows the studio's label |
| 2 | Spike: sign-in, renewal and the device flow against Keycloak, and one hosted service; a WebDAV server and an S3 service taking the tokens. The points of §12 | Each point of §12 has an answer |
| 3 | Accounts: `accounts` and derived `bearer` credentials, sign-in in the app, the store, renewal and the lock in the library, the 401 retry, the Logins tab, toast and status bar | A stage on a WebDAV server behind a login service opens after one sign-in, stays open past the token's life, and `usdcat` opens it too |
| 4 | The device flow, `usdcc_node login`, `logout` and `accounts`; `command` accounts | A node renders from that server, signed in by device code, and by a command |
| 5 | `s3-web-identity` | A stage on MinIO, and on AWS, opens with keys from the account |
| 6 | A studio config's `include` and `assets.config` with an account; the sign-in before the start | A required, protected config holds the start for a sign-in the first time, and never again |

Phase 1 needs nothing of the rest and no decision of §14.

## 12. To try in the spike

*Not checked,* and each can change the plan:

- **The port.** Whether a login service lets a registered `http://127.0.0.1` address come back on
  any port. One that doesn't needs a list of ports in the file.
- **How long a refresh token lives,** with and without `offline_access`, and whether the service
  gives a new one with each renewal.
- **Windows Credential Manager's size limit** for one item (2,560 bytes, *from its documentation*)
  against a real refresh token. Too long means several items.
- **Which token a server wants:** the access token, or the ID token, for WebDAV behind a proxy and
  for STS on AWS and on MinIO. A credential may need `"send": "id"`.
- **The proxy.** The library's requests go through libcurl, the app's through Qt with the system's
  proxy. Whether libcurl reaches a login service behind a studio's proxy.
- **The browser on Linux** without a desktop session, and through WSL.
- **An S3 service with STS to try `s3-web-identity` on.** rclone's and Garage, which the S3 spike
  used, have none, and MinIO's image is no longer public ([S3_RESOLVER.md](../done/S3_RESOLVER.md) §8.1).
  What is left: AWS itself, which needs a login service it can reach from the internet (a hosted
  one, not Keycloak on this machine); MinIO built from its source; or Ceph's gateway.

## 13. Testing

- **A login service in the tests' server:** discovery, the login page as a redirect, the token
  endpoint with refresh tokens that change, the device flow, STS, and switches for an expired or
  revoked token.
- **`usdcc_assets`:** parsing and its mistakes; qualifying, and a source naming another's account;
  renewal before expiry, after a 401, and refused; two processes renewing at once keep one
  sign-in; a changed issuer signs out; no token over `http://`, to another host, or in a log, a
  context or a debug string.
- **The app,** under a test profile, with a store of the test's own: signing in with the test
  pressing the service's "page", cancel and timeout, the Logins tab's states, the toast.
- **`usdcc_node`:** `login` by device code, a `command` account, variables winning when nobody
  is signed in, and a required config without a sign-in exiting with 1.
- **By hand:** Keycloak, a hosted service, and the systems' stores with a real refresh token.

## 14. Open questions

| # | Question | Proposed |
|---|---|---|
| 1 | Which login services do the studios this is for run? | Not known. Keycloak first: it is free to run and plain OIDC. This decides whether phase 3 comes before phase 4's `command` accounts |
| 2 | May a source the user added by URL define an account? | Yes, with its login host shown when it is added (§9). The other way: only studio configs and the personal file |
| 3 | May a protected config hold up the start? | Only one named `required` (§7) |
| 4 | Where do accounts live in the interface? | In Asset Servers > Logins at first. They serve configs and packs too, so a dialog of their own (Edit > Accounts) may be right |
| 5 | Keep the access token in the system's store, so a short-lived tool doesn't renew on every run? | No: it is one request, and a store may ask the user for each read |
| 6 | A source entry in the personal file naming a personal account for its own URL? | Not at first: `<alias>/@source` as a saved login covers it |

## 15. Not planned

- **Secrets in a file,** a client secret included.
- **A login page inside usdcc** (an embedded browser): the system's browser has the user's
  password manager and second factor, and shows the address.
- **A token service of usdcc's own design** (ASSET_SOURCES.md §6 item 2): OIDC and STS do what it
  was for.
- **Digest, NTLM and Kerberos** in the HTTP client ([WEBDAV_RESOLVER.md](../done/WEBDAV_RESOLVER.md) §7
  item 1): unchanged by this, and a `command` account covers Kerberos.
- **Accounts for the render queue's web page** (RENDER_NODE.md §4.5) and for viewers of a web view.

## 16. Later

- **Who may do what** in the render queue, the hub and the relay, from the asset server's users:
  [DIRECTORY.md](DIRECTORY.md). A signed-in user is matched to one of them (its §7).
- **Token exchange** (a token for one server's audience), where a login service gives tokens per
  service.
- **A token for plugins,** `usdcc.assets.token("studio-a/sso")`, so a pipeline plugin calls the
  studio's tracking system as the signed-in user.
- **Registries behind a login,** when PLUGIN_REGISTRY.md comes back.
