# Installing and running the asset server

A guide for whoever sets up and looks after a studio's asset server: from an empty machine to
artists opening and saving stages through `usdcc://` paths, and what to do after that.

- **The design** is [ASSET_SERVER.md](../in-progress/ASSET_SERVER.md), and every command, option and API call
  is in the package's [README](../../src/usdcc_assetserver/README.md). This page is the order to
  do things in, and why.
- **It's being built.** Reading, saving, revisions, labels and the server's web page work.
  Metadata, search and the change feed come later ([ASSET_SERVER.md](../in-progress/ASSET_SERVER.md) §15).
- **What was run for this guide, and what wasn't,** is in [§12](#12-what-was-tried).

Contents:

1. [What you're setting up](#1-what-youre-setting-up)
2. [What you need](#2-what-you-need)
3. [Quick start: one machine, with Docker Compose](#3-quick-start-one-machine-with-docker-compose)
4. [A studio setup, step by step](#4-a-studio-setup-step-by-step)
5. [Addresses and HTTPS](#5-addresses-and-https)
6. [Logins](#6-logins)
7. [Connecting usdcc](#7-connecting-usdcc)
8. [Working with a library](#8-working-with-a-library)
9. [Looking after it](#9-looking-after-it)
10. [Without usdcc: curl and scripts](#10-without-usdcc-curl-and-scripts)
11. [When something is wrong](#11-when-something-is-wrong)
12. [What was tried](#12-what-was-tried)

## 1. What you're setting up

Two programs, and both must be reachable from the artists' machines:

```
  an artist's machine (usdcc, curl, a script)
      |                                    |
      | 1. asks, with its token            | 2. reads or writes the file,
      v                                    v    with the URL it was given
  the asset server, port 8443   --->   the S3 store, port 9000
  (usdcc-assetserver)          signs   (RustFS)
      ^                                    |
      +------ 3. reports every change -----+
```

- **The store** keeps the files. It's an S3 store, [RustFS](https://github.com/rustfs/rustfs)
  1.0.7 being the one this is tried with.
- **The asset server** knows who may do what. It lists folders, and for a file it answers with a
  URL of the store's, signed for that one file and good for five minutes. No file passes through
  it, so it needs little.
- **A library** is one bucket of the store, with its versions kept. Its name is the first part
  of a path: `usdcc://show/Props/Crate/Crate.usd` is in the library `show`.
- **The store tells the server of every change,** so the server's listing follows what's in the
  store, whoever wrote it.
- **A login** is a token the server made for a user. The store's own keys never leave the
  server's machine.

## 2. What you need

| What | |
|---|---|
| A machine for the server and the store | Linux is what it's run on in CI. They can be two machines |
| Either Docker with Compose | For [§3](#3-quick-start-one-machine-with-docker-compose): nothing else to install |
| Or Python 3.13 or newer, and an S3 store | For [§4](#4-a-studio-setup-step-by-step). [uv](https://docs.astral.sh/uv/) brings a Python when the system's is older |
| The server's wheel, from a release | `usdcc_assetserver-<version>-py3-none-any.whl`, with every release from 26.12.4 on (below) |
| Two addresses the artists' machines reach | The server's and the store's: [§5](#5-addresses-and-https) |
| usdcc with the `usdcc` protocol | Release 26.12.4 or newer. In a build from source the plugin is in unless `USDCC_BUILD_ASSETSERVER` was turned off ([BUILD_OPTIONS.md](../in-progress/BUILD_OPTIONS.md)) |

- **The wheel** is among the files of a release on
  [the releases page](https://github.com/olihey/usdcc/releases), and installs from its URL with
  no checkout of the repository ([§4.1](#41-install-the-server)). Pure Python, so one file for
  every system. A release's usdcc is tested against the server of the same release.
- **Only the compose file needs a checkout** ([§3](#3-quick-start-one-machine-with-docker-compose)):
  it builds the server's image from the source beside it.
- **Three secrets to make up** before you start: the store's access key and secret key, and a
  token the store sends with its reports to the server. Any long random strings:
  `openssl rand -hex 24` makes one.

## 3. Quick start: one machine, with Docker Compose

The store, a library named `show` and the server, over plain HTTP. Good for trying it, and for a
small studio on a network of its own. It's what CI runs.

**1. The secrets, in a file only you can read.** Not in the repository's folder: nothing there
keeps git from taking it.

```
mkdir -p ~/.config/usdcc-assetserver
cat > ~/.config/usdcc-assetserver/compose.env <<'END'
STORE_ACCESS_KEY=<a random string>
STORE_SECRET_KEY=<another>
STORE_EVENTS_TOKEN=<a third>
STORE_PUBLIC_URL=http://assets.studio.local:9000
PAGE_ORIGIN=http://assets.studio.local:8443
LIBRARY=show
END
chmod 600 ~/.config/usdcc-assetserver/compose.env
```

- **`STORE_PUBLIC_URL`** is the store's address as the *artists' machines* reach it. It's
  written into every signed URL. Left out, it's `http://localhost:9000`, which only works on
  the machine itself.
- **`PAGE_ORIGIN`** is the server's address as the artists type it into a browser. The store takes
  uploads from the server's page at that address only. `http://localhost:8443` when it's left out.
- **`LIBRARY`** is 3 to 63 lowercase letters, digits and `-`. `show` when it's left out.

**2. Get the compose file, and start it.** It's in the repository, beside the source its image
is built from, so this is the one setup that takes a checkout. Of the release's tag:

```
git clone --depth 1 --branch 26.12.4 https://github.com/olihey/usdcc
cd usdcc/src/usdcc_assetserver
docker compose --env-file ~/.config/usdcc-assetserver/compose.env up --detach --build
```

Three things happen in order: RustFS starts, `setup` makes the library and ends, and the server
starts on port 8443. Then:

```
curl http://127.0.0.1:8443/
```

answers `{"name":"usdcc-assetserver","api":"/api/v1","page":"/ui/"}`.

**3. Make a login for yourself,** as who runs the server. The token is printed once and can't be
shown again.

```
docker compose --env-file ~/.config/usdcc-assetserver/compose.env run --rm --no-deps -T \
    server users add oli --state /state --library '*' --may admin
```

Every `docker compose` command for this setup takes the same `--env-file`. With that token, open
`http://<this machine>:8443/` in a browser: **Admin > Users** makes everybody else's login
([§6](#6-logins)), and more libraries are made there too.

**4. Ask the server something with it.**

```
curl --oauth2-bearer "<the token>" http://127.0.0.1:8443/api/v1
```

answers with the server's version and the libraries you may use, each with its URL. That URL,
`http://<this machine>:8443/api/v1/libraries/show`, is what usdcc is given in
[§7](#7-connecting-usdcc).

**5. Stopping and starting.** `docker compose … down` stops both, `up --detach` starts them
again. The library and the logins are in two volumes (`store-data`, `server-state`) and are
still there. `down --volumes` removes them: don't, unless you mean to lose the library.

What this setup doesn't have: HTTPS, and a store on another machine. For
those, [§4](#4-a-studio-setup-step-by-step) and [§5](#5-addresses-and-https), or a copy of
`compose.yaml` changed to suit.

## 4. A studio setup, step by step

The same parts as the compose file, put up one at a time. The examples keep everything on one
machine, `assets.studio.local`, with the configuration in `/etc/usdcc-assetserver` and the
server's state in `/var/lib/usdcc-assetserver`.

### 4.1 Install the server

The wheel of a release, into an environment of its own, as a user made for it. With the
release's version in the first line:

```
VERSION=26.12.4
WHEEL=https://github.com/olihey/usdcc/releases/download/$VERSION/usdcc_assetserver-$VERSION-py3-none-any.whl

sudo useradd --system --home /var/lib/usdcc-assetserver --create-home assets
sudo install -d -m 750 -g assets /etc/usdcc-assetserver
sudo install -d -o "$USER" /opt/usdcc-assetserver /opt/usdcc-assetserver-python
export UV_PYTHON_INSTALL_DIR=/opt/usdcc-assetserver-python
uv venv --managed-python --python 3.13 /opt/usdcc-assetserver
uv pip install --python /opt/usdcc-assetserver/bin/python "$WHEEL"
sudo ln -s /opt/usdcc-assetserver/bin/usdcc-assetserver /usr/local/bin/usdcc-assetserver
sudo -u assets /opt/usdcc-assetserver/bin/usdcc-assetserver --version
```

The last line answers the release, `usdcc-assetserver 26.12.4`, and that the server's user can
run it.

- **The command is `/opt/usdcc-assetserver/bin/usdcc-assetserver`.** The link puts it on the
  `PATH` of a shell as `usdcc-assetserver`. `sudo` has a `PATH` of its own, which on some
  systems leaves `/usr/local/bin` out, so what's run as the server's user below is written
  with the whole path.
- **`UV_PYTHON_INSTALL_DIR` and `--managed-python`** keep the Python that uv fetches beside the
  environment. Without them it's in your own home folder, which the server's user can't reach
  on many systems: the command is then there and can't be run.

- **`assets`** is the user the server runs as. Its home is the server's state.
- **`/etc/usdcc-assetserver`** is for the secrets of the steps below: root's, and readable by
  the server's user.
- **FastAPI, uvicorn and httpx** come from PyPI with it, so the machine needs to reach PyPI
  once, or a mirror of the studio's.
- **Without uv,** on a system whose Python is 3.13 or newer:
  `python3 -m venv /opt/usdcc-assetserver`, then
  `/opt/usdcc-assetserver/bin/pip install "$WHEEL"`.
- **For your own user,** to try it: `uv tool install "$WHEEL"` puts `usdcc-assetserver` on
  your `PATH`.
- **The newest release, without its version:** every release after 26.12.4 also has
  `usdcc_assetserver.txt`, a requirements file of one line that names its wheel. In place of
  the line with `"$WHEEL"`:

  ```
  uv pip install --python /opt/usdcc-assetserver/bin/python \
      -r https://github.com/olihey/usdcc/releases/latest/download/usdcc_assetserver.txt
  ```

  With pip it is `pip install -r` and the same address. "Latest" is the newest release that
  isn't a prerelease, so the address answers once there is one with this file.
- **A prerelease's wheel** is named as pip writes versions: the release `26.12.5-beta.1` has
  `usdcc_assetserver-26.12.5b1-py3-none-any.whl`. The release's page has the name.
- **The versions it's tested with** are pinned in the repository, in
  `src/usdcc_assetserver/requirements.txt`. To have exactly those: `pip install -r` that file
  first, then the wheel with `--no-deps`.
- **As a container,** from a checkout: `docker build -t usdcc-assetserver src/usdcc_assetserver`.
  The image's command is `usdcc-assetserver`, its state is the volume `/state`, and it listens
  on 8443.

### 4.2 Start the store

Any S3 store that does what [ASSET_SERVER.md](../in-progress/ASSET_SERVER.md) §4.1 lists. For RustFS, these
variables are what make it report its changes to the server. Put them in a file,
`/etc/usdcc-assetserver/store.env`, that only root reads (`chmod 600`):

```
RUSTFS_ACCESS_KEY=<the store's access key>
RUSTFS_SECRET_KEY=<the store's secret key>
RUSTFS_CONSOLE_ENABLE=false
RUSTFS_NOTIFY_ENABLE=true
RUSTFS_NOTIFY_WEBHOOK_ENABLE_PRIMARY=on
RUSTFS_NOTIFY_WEBHOOK_ENDPOINT_PRIMARY=http://host.docker.internal:8443/store-events
RUSTFS_NOTIFY_WEBHOOK_AUTH_TOKEN_PRIMARY=<the events token>
RUSTFS_OUTBOUND_ALLOW_ORIGINS=http://host.docker.internal:8443
```

```
sudo docker run --detach --name library-store --restart unless-stopped \
    --env-file /etc/usdcc-assetserver/store.env \
    --add-host=host.docker.internal:host-gateway \
    --publish 9000:9000 --volume library-data:/data \
    rustfs/rustfs:1.0.7
curl http://127.0.0.1:9000/health/ready
```

- **`PRIMARY`** is a name of your choosing. It comes back in `setup`'s `--events` below:
  `arn:rustfs:sqs:us-east-1:primary:webhook`.
- **The endpoint is the server as the store reaches it.** From a container that's
  `host.docker.internal` with the `--add-host` above. For a RustFS installed without Docker it's
  `http://127.0.0.1:8443/store-events`.
- **`RUSTFS_OUTBOUND_ALLOW_ORIGINS` is easy to miss.** RustFS posts to no address on its own
  machine or network unless its origin is in that list, and says nothing when it doesn't.
- **Pin the release.** RustFS is young. Before a newer one holds a library, run the package's
  tests against it ([README](../../src/usdcc_assetserver/README.md), "Tests").
- **The library is the volume `library-data`.** That's what a backup is of
  ([§9.1](#91-what-to-back-up)).

### 4.3 Give the server the store's keys

The keys are never an argument: a command line shows in a process list. A file only the
server's user can read:

```
sudo tee /etc/usdcc-assetserver/keys.json > /dev/null <<'END'
{"access_key": "<the store's access key>", "secret_key": "<the store's secret key>"}
END
sudo chown assets /etc/usdcc-assetserver/keys.json
sudo chmod 600 /etc/usdcc-assetserver/keys.json
```

The server warns when others can read the file. Without `--store-keys` the keys are read from
`USDCC_ASSETSERVER_STORE_ACCESS_KEY` and `USDCC_ASSETSERVER_STORE_SECRET_KEY`.

The token the store sends with its reports goes into a second file, with the token alone in
it. It's the value of `RUSTFS_NOTIFY_WEBHOOK_AUTH_TOKEN_PRIMARY` in the store's file of
[§4.2](#42-start-the-store), so it can be taken from there:

```
sudo sh -c "grep '^RUSTFS_NOTIFY_WEBHOOK_AUTH_TOKEN_PRIMARY=' /etc/usdcc-assetserver/store.env \
    | cut -d= -f2- > /etc/usdcc-assetserver/events-token"
sudo chown assets /etc/usdcc-assetserver/events-token
sudo chmod 600 /etc/usdcc-assetserver/events-token
```

`serve` stops when `--events-token-file` names a file that isn't there or is empty.

### 4.4 Make the library

```
sudo -u assets /opt/usdcc-assetserver/bin/usdcc-assetserver setup \
    --store http://127.0.0.1:9000 --library show \
    --store-keys /etc/usdcc-assetserver/keys.json \
    --events arn:rustfs:sqs:us-east-1:primary:webhook \
    --origin http://assets.studio.local:8443
```

It answers what the store has now:

```
The library 'show' is there: a bucket with its versions kept, and its changes reported to arn:rustfs:sqs:us-east-1:primary:webhook. The server's page may upload to it from http://assets.studio.local:8443.
```

- **`--origin`** is the server as a browser reaches it, for uploads from the server's page. Left
  out, the page can do everything but upload, until somebody allows it there ([§6.1](#61-the-servers-page)).

- **`--store`** is the store as *this machine* reaches it: a scheme, a host and maybe a port,
  with no path.
- **Without `--events`** a new library reports nothing, and `setup` says so. The server then
  only learns of changes by scanning ([§9.2](#92-the-index-and-scans)).
- **Running it again changes nothing.** It's also how to check a library: the answer is what
  the store says, not what was asked.
- **Another library** is `setup` once more with another name. Not `join`: `usdcc://join/…` is an
  invite link of Peers.

### 4.5 Make a first login

```
sudo -u assets /opt/usdcc-assetserver/bin/usdcc-assetserver users add oli \
    --state /var/lib/usdcc-assetserver \
    --library '*' --may admin
```

That's yours, as who runs the server: with it the server's page makes the others. The token is the
one line on the output. More in [§6](#6-logins).

### 4.6 Start the server

```
sudo -u assets /opt/usdcc-assetserver/bin/usdcc-assetserver serve \
    --store http://127.0.0.1:9000 \
    --store-public-url http://assets.studio.local:9000 \
    --store-keys /etc/usdcc-assetserver/keys.json \
    --events-token-file /etc/usdcc-assetserver/events-token \
    --events arn:rustfs:sqs:us-east-1:primary:webhook \
    --library show --state /var/lib/usdcc-assetserver
```

- **`--store-public-url`** is the store as the *artists' machines* reach it, when that isn't
  `--store`. It's what signed URLs name, so a wrong one fails only when a file is fetched.
- **`--library`** once for each library to serve. Those made on the server's page are served
  without being named here.
- **`--events`**, as for `setup`, makes a library that's made on the page report its changes.
- **`--state`** is a folder for the index (`index.sqlite`), the logins (`users.json`) and the
  libraries added on the page (`libraries.json`).
- **It listens on every address, port 8443.** `--host` and `--port` change that.
- **It checks the store as it starts:** a library with no bucket, or wrong keys, stops it with a
  sentence that says which.
- **Two warnings worth reading** in what it prints: no token for the store's events (the index
  then only follows the store by scans), and no user with a token yet.

Check it from another machine:

```
curl http://assets.studio.local:8443/
curl --oauth2-bearer "<the token>" http://assets.studio.local:8443/api/v1
```

### 4.7 Keep it running

A systemd unit, `/etc/systemd/system/usdcc-assetserver.service`, as an example:

```
[Unit]
Description=usdcc asset server
After=network-online.target
Wants=network-online.target

[Service]
User=assets
ExecStart=/opt/usdcc-assetserver/bin/usdcc-assetserver serve \
    --store http://127.0.0.1:9000 \
    --store-public-url http://assets.studio.local:9000 \
    --store-keys /etc/usdcc-assetserver/keys.json \
    --events-token-file /etc/usdcc-assetserver/events-token \
    --events arn:rustfs:sqs:us-east-1:primary:webhook \
    --library show --state /var/lib/usdcc-assetserver
Restart=on-failure

[Install]
WantedBy=multi-user.target
```

```
sudo systemctl daemon-reload
sudo systemctl enable --now usdcc-assetserver
journalctl -u usdcc-assetserver -f
```

The order doesn't matter much: the store keeps its reports while the server is away, and the
server scans the store when its index is new.

## 5. Addresses and HTTPS

An artist's machine talks to two programs: the server, and then the store at whatever address
the signed URL says. That address is part of the signature, so it must be the one the artist's
machine really uses.

| Setup | Artists reach | For | Against |
|---|---|---|---|
| **Two ports** | `assets.studio.local:8443` and `assets.studio.local:9000` | Nothing else to install: the compose file as it is | Two ports open, and a certificate set up in two programs |
| **Two names, one proxy** | `assets.studio.local` and `store.studio.local`, both on 443 | One port, and certificates in one place | The proxy must pass requests to the store unchanged |

One name with a path for each (`/store/…`) isn't offered: the path is signed, and a proxy that
removes `/store` breaks every URL.

**The rules:**

- **Both https, or both http.** usdcc won't go from an https server to an http store, and says
  so.
- **Over plain http the token is sent as it is.** usdcc does send it, and warns once for each
  host. Fine on a network of the studio's own, not beyond it.
- **A certificate must be one the artists' systems trust already.** usdcc has no setting for a
  studio's own certificate authority yet. On Windows a CA in the system's store is trusted; a
  self-signed certificate isn't reachable anywhere.
- **Outside the studio:** keep the server and the store inside the network, and let artists
  outside come in over the studio's VPN. The store's S3 port on the internet is a second thing
  to keep patched.

**HTTPS without a proxy** is the server's own: `--certfile cert.pem --keyfile key.pem`. The
store then needs its certificate set up in its own way, and `--store-public-url` is an
`https://` address.

**HTTPS with a proxy,** two names. What the server is told:

```
usdcc-assetserver serve --host 127.0.0.1 \
    --store http://127.0.0.1:9000 --store-public-url https://store.studio.local \
    --public-url https://assets.studio.local …
```

- **`--public-url`** is the server's own address as clients reach it. It's what `GET /api/v1`
  answers as each library's URL.
- **The store still reports to the server directly,** on the machine itself, and through no
  proxy.
- **For the store's name, the proxy changes nothing:** the `Host` header and the path go
  through as they came, with no limit on a body's size (one upload is up to 5 GiB), and nothing
  is kept back to be sent later.

With nginx that's a sketch like this one:

```
server {
    listen 443 ssl;
    server_name assets.studio.local;
    location / {
        proxy_pass http://127.0.0.1:8443;
        proxy_set_header Host $host;
    }
}
server {
    listen 443 ssl;
    server_name store.studio.local;
    client_max_body_size 0;
    proxy_request_buffering off;
    location / {
        # No path after the port: nginx then passes the request's own, untouched.
        proxy_pass http://127.0.0.1:9000;
        proxy_set_header Host $host;
    }
}
```

## 6. Logins

A user has tokens, and for each library a list of what they may do. All of it is `users.json`
in `--state`, and **the server sees a change at once,** with no restart.

```
usdcc-assetserver users add anna --state /var/lib/usdcc-assetserver --library show --may read,write
usdcc-assetserver users list --state /var/lib/usdcc-assetserver
usdcc-assetserver users remove anna --state /var/lib/usdcc-assetserver
```

- **With the setup of §4,** each is run as the server's user:
  `sudo -u assets /opt/usdcc-assetserver/bin/usdcc-assetserver users …`. `users.json` can be
  read by who wrote it and nobody else, so one that root wrote is one the server can't read.
- **With the compose file,** the same after
  `docker compose --env-file … run --rm --no-deps -T server`, and `--state /state`.

| `--may` | Lets the user |
|---|---|
| `read` | List folders and read files. What a user gets when `--may` is left out |
| `write` | Save, delete and move files, and publish a revision |
| `labels` | Set, move and remove labels such as `approved` |
| `meta` | Nothing yet: it's for metadata, which comes later |
| `admin` | All of them |

- **`add` prints a token, once.** The server keeps only its SHA-256. The token alone is on the
  standard output, so a script can take it: `TOKEN="$(usdcc-assetserver users add …)"`.
- **`--library '*'`** is every library the server has.
- **To change what a user may do** from the command line, `add` again with the new `--may`. It replaces what they
  had in that library, and it also makes one more token: the tokens they have keep working, with
  the new rights.
- **A lost or leaked token** is taken back on the server's page, and the user's others go on
  working. From the command line: `remove` the user, which takes every token of theirs, then
  `add` them again and hand out the new one.
- **`list`** shows each user, how many tokens they have, and their rights. Never a token.
- **A user for each person,** not one for the studio: who saved and who published is recorded
  with every change.
- **The server's permissions hold for what the server signs.** Someone with keys of the store
  itself can still write to the bucket with any S3 tool. Give those to administrators only.

### 6.1 The server's page

`http://assets.studio.local:8443/` in a browser, with a token. Everybody can browse there what
their token may read, and upload, remove, publish and label where it may. With `admin`
in every library (`--library '*' --may admin`) there's also:

- **Admin > Users:** **Add User…** takes a name and a table of rights, and shows the new token
  once. **Rights…** changes them and leaves the tokens as they are. The button with the number of
  tokens lists them, each with what it's for, to make another or take one back.
- **Admin > Libraries:** **New Library…**, **Add Existing…** for a bucket the store has, and for each
  library its labels, a scan, and taking it off the server. That last one leaves the bucket and
  everything in it.

Good to know:

- **The last user who runs the server** can't be removed, and can't give that up.
- **Changes are seen at once,** in the page and on the command line: both write `users.json`.
- **Uploads blocked?** The page says the store didn't take the file. **Admin > Libraries** shows it
  under **Uploads here**, and **Allow Uploads From This Page** in the row's menu sets it. It's for
  the address the page is open at: `http://assets:8443` is another than
  `http://assets.studio.local:8443`.
- **A store whose key may not set that** has a setting of its own. RustFS:
  `RUSTFS_CORS_ALLOWED_ORIGINS=http://assets.studio.local:8443`, for every bucket.
- **The token is kept until the tab is closed,** and no longer.

## 7. Connecting usdcc

On each artist's machine, once:

1. **Edit > Asset Servers…**, the **Servers** tab, **Add from Server…**
2. **The address** is the server's own: `http://assets.studio.local:8443`. No library in it.
3. **A credential** for it: an id of your choosing, such as `assets`. Every asset server needs
   one.
4. **Login…** beside it, with **Token** chosen, and the token `users add` printed. It's saved in
   the system's own store (Credential Manager, the Keychain, the desktop's keyring) and never in
   the configuration. The **Logins** tab lists it.
5. **Add** asks the server which libraries the token may read, and adds each as a server, under
   the library's name. The name is what paths begin with: `usdcc://show/…`. A library that's
   here already is left as it is.
6. **Test** asks the server for a library's root folder.
7. **Save.**

**One library by hand** is **Add Server…** instead: an id, the protocol `usdcc`, and as the URL
the library's, which ends in its name: `http://assets.studio.local:8443/api/v1/libraries/show`.
A library made on the server later is added either way; **Add from Server…** again adds only
what's new.

After that **File > Open** has the library among its places, and stages open from
`usdcc://show/…`.

**The same as a file,** for a machine with nobody at it, or to hand out. `assets.json` in
usdcc's configuration folder, or the file `USDCC_ASSETS_CONFIG` names:

```json
{
  "endpoints": {
    "show": { "scheme": "usdcc", "url": "http://assets.studio.local:8443/api/v1/libraries/show", "credential": "assets" }
  }
}
```

- **The token for it** can come from a variable where there's no keyring, as on a render farm:
  `USDCC_ASSETS_ASSETS_TOKEN`, which is `USDCC_ASSETS_<the credential's id in capitals>_TOKEN`.
- **For every seat at once,** a studio config names such a file
  ([STUDIO_CONFIG.md](../done/STUDIO_CONFIG.md)). Each artist still logs in with a token of their
  own.
- **Environments** are for when one name should mean several servers, a test library stacked
  over the production one say ([REMOTE_ASSETS.md](../in-progress/REMOTE_ASSETS.md) §4). One library needs
  none.
- **Two servers for one library** (a mirror) and working offline from the cache are the same as
  for the other protocols ([REMOTE_ASSETS.md](../in-progress/REMOTE_ASSETS.md) §5, §7).

## 8. Working with a library

### 8.1 Putting what you have into it

A folder of assets that exists is copied into the bucket with any S3 tool, with the store's own
keys. The store reports each file and the server lists it some seconds later.

```
export AWS_ACCESS_KEY_ID=<the store's access key> AWS_SECRET_ACCESS_KEY=<the store's secret key>
export AWS_REQUEST_CHECKSUM_CALCULATION=when_required
aws --endpoint-url http://127.0.0.1:9000 --region us-east-1 s3 cp --recursive /srv/assets s3://show/
```

- **The third variable** makes plain uploads, with no checksum trailing the body. It's how CI
  puts its test library in.

- **A folder in the library is a folder in the bucket:** `/srv/assets/Props/Crate/Crate.usd`
  becomes `usdcc://show/Props/Crate/Crate.usd`.
- **Names that aren't paths aren't listed:** `a//b`, a name with a backslash, a key that ends in
  `/`. They're in the store, and no file of the library.
- **Folders whose name begins with a dot** are the server's own, as `.asset_info`. They aren't
  listed, and no client writes there.

### 8.2 Opening and saving in usdcc

- **Opening** fetches each file from the store and keeps it in usdcc's cache.
- **Saving** a layer that was opened from the library, or a stage or layer to a new path in it,
  writes to the library when the login has `write`.
- **A save replaces the version that was opened, and no other.** When someone else saved in
  between, usdcc says the file changed on the server and writes nothing: reload, and make the
  changes again. The store decides, so two people saving at the same moment can't both win.
- **A login that may only read** finds out when it saves: the server's refusal is the message.
- **Delete and move aren't in usdcc yet.** Files and folders are removed on the server's page
  ([§6.1](#61-the-servers-page)), and the API has both
  ([§10](#10-without-usdcc-curl-and-scripts)).

### 8.3 Revisions and labels

A save changes the newest files only. **A revision is made when someone publishes:** a numbered
record of one file as it is now. Every file has its own revisions and labels.

- **A revision is a path:** `usdcc://show/Props/Crate/Crate.usd@3` is revision 3 of
  `Crate.usd`. `Props/Crate/Crate.usd` is always the newest.
- **A label is a name on a revision:** `Props/Crate/Crate.usd@approved`. A shot that references
  the approved crate gets the new one when the label moves.
- **A library has a list of its labels,** and only those can be put on a revision. Each is
  **unique**, on one revision of a file at a time, or **shared** between as many as it's put on,
  and a path pinned to a shared one reads the newest of them. A new library has `approved`,
  unique.
- **References in a pinned file get the newest** of what they name, unless they're pinned
  themselves: `./textures/wood.png@2`.
- **Publishing a folder** publishes each file directly in it that changed since its last
  revision.
- **A pinned path is read only.**

In usdcc these are in the menu of any path into the library, the Open dialog's too:

| Command | Needs | Does |
|---|---|---|
| **Publish…** | `write` | Asks for a note, and makes the file's next revision, unless it hasn't changed |
| **Label ▸** | what the label says | The library's labels, the ones the path's revision has checked. Picking one puts it on or takes it off, after saying what paths pinned to it read from then on. For several files at once too |
| **Show History…** | `read` | The file's revisions and labels. A row's menu has **Label ▸** for that revision |
| **Copy Link to This Revision** | `read` | The path, pinned to its number |

- **A file written around the server,** with an S3 tool, is in the next revision someone
  publishes.
- **In the Open dialog** a Labels column shows each file's labels, and a filter beside the file
  types lists only the files with one. A file chosen from such a list is written with that label.

**Setting up a show's labels** is an administrator's. In usdcc: **Manage Labels…** in the menu
of the library's row in Edit > Asset Servers, or in the status bar's environment menu. On the
server's machine:

```sh
usdcc-assetserver labels add review --store http://127.0.0.1:9000 --library show \
    --state /var/lib/usdcc-assetserver --shared --needs write --description "Ready for dailies"
usdcc-assetserver labels list --store http://127.0.0.1:9000 --library show
```

- **`--needs`** is the right that puts the label on and takes it off: `write`, `labels` or
  `admin`.
- **A label that's on a revision can't be removed,** only retired: it's read where it is and
  can be taken off, but isn't put on any more.
- **A shared label can be made unique** only while no file has it on two revisions.

## 9. Looking after it

### 9.1 What to back up

| What | Where | If it's lost |
|---|---|---|
| The library: files, their versions, revisions and labels | The store's data (`library-data`, or `store-data` with the compose file) | It's gone |
| The logins | `users.json` in `--state` (the volume `server-state`) | Every user needs a new token |
| The libraries added on the page | `libraries.json` in `--state` | Add them again, with Add Existing |
| The index | `index.sqlite` in `--state` | Nothing: the server scans the store when it starts |
| The store's keys, the events token | `/etc/usdcc-assetserver` | Set new ones in the store and the server |

- **A backup is the store's:** its replication, or a copy of the bucket with its versions.
- **A plain copy out of the bucket** (`aws … s3 cp --recursive s3://show/ /backup/show`) is the
  newest of everything as a folder, without the older versions.
- **Leave the store's own rules for old versions off.** A rule that removes old versions removes
  what a revision names.

### 9.2 The index and scans

The server's listing is its index, which follows the store by the store's reports. A scan makes
the index equal to the store whatever was reported.

- **The server scans by itself** when its index is new, and every 24 hours
  (`--scan-hours`, `0` for never).
- **By hand,** also while the server runs:

  ```
  sudo -u assets /opt/usdcc-assetserver/bin/usdcc-assetserver scan \
      --store http://127.0.0.1:9000 --store-keys /etc/usdcc-assetserver/keys.json \
      --library show --state /var/lib/usdcc-assetserver
  ```

  It answers how many files there are, and how many the index didn't know, had changed, or are
  gone. Numbers other than zero mean something reached the store that the server wasn't
  told of: see [§11](#11-when-something-is-wrong).
- **To start the index over,** stop the server, delete `index.sqlite`, and start it.

### 9.3 Is it up?

- **`GET /`** answers without a login: `curl -f http://assets.studio.local:8443/`. Use it for a
  health check.
- **`/docs`** on the server is every call with every field, made from the code.
- **The log** is on the standard error: each request with its status, and each scan.
  `--log-level debug` says more.

### 9.4 More libraries

**New Library…** on the server's page ([§6.1](#61-the-servers-page)), with no restart. Or on the
command line:

```
usdcc-assetserver setup --store … --library characters --store-keys … --events …
```

Then `--library characters` beside the others on `serve`, a restart, and for each user
`users add <name> --state … --library characters --may …`. One server, one store, a bucket each.
In usdcc each library is a server of its own in Asset Servers, with the same credential.

### 9.5 Bringing a file back

- **An older version of a file** is in the store while its bucket keeps versions, which a
  library's does. Any S3 tool that lists versions can fetch one.
- **A deleted file** has a marker over its versions. Removing that marker in the store brings
  the file back.
- **A published revision** is read through its path, `Props/Crate/Crate.usd@3`, and copied from there.

### 9.6 A newer server

- **Installed from the wheel:** the newer release's wheel into the same environment, and a
  restart:

  ```
  uv pip install --python /opt/usdcc-assetserver/bin/python <the newer wheel's URL>
  sudo systemctl restart usdcc-assetserver
  ```
- **With the compose file:** the checkout at the newer release's tag, then
  `docker compose --env-file … up --detach --build`.
- **Nothing to migrate in the state:** the index is made again from the store when it has to be.

### 9.7 Limits worth knowing

| What | Is |
|---|---|
| One upload | Up to 5 GiB. An upload in parts isn't signed yet |
| A signed URL | Good for five minutes. A client asks again |
| A folder in one answer | 1,000 entries (`--folder-limit`). Larger folders still open, with a question for each file |
| A folder's move | Kept in the server's memory. A server stopped in the middle leaves the copies in both places: ask for the move again |
| The listing | Some seconds behind a write. A file is read by its path at once |
| The clocks | A signed URL ends by the store's clock. Keep both machines' clocks right when they're two |

## 10. Without usdcc: curl and scripts

Every call is under `/api/v1`, with `Authorization: Bearer <token>`. The whole table is in the
[README](../../src/usdcc_assetserver/README.md), "The API". The ones an administrator reaches
for:

```
S=http://assets.studio.local:8443/api/v1/libraries/show

# What's in a folder, and a file's facts.
curl --oauth2-bearer "$TOKEN" $S/tree/Props/Crate
curl --oauth2-bearer "$TOKEN" --head $S/files/Props/Crate/Crate.usd

# A file. -L follows to the store, and leaves the token behind as it should.
curl --oauth2-bearer "$TOKEN" -L -O $S/files/Props/Crate/Crate.usd

# A move, and a delete. Both need write.
curl --oauth2-bearer "$TOKEN" $S/move --json '{"from": "Props/Crate", "to": "Props/OldCrate"}'
curl --oauth2-bearer "$TOKEN" -X DELETE $S/files/Props/OldCrate/Crate.usd

# A revision of a file, a label on it, and the file's history.
curl --oauth2-bearer "$TOKEN" $S/revisions/Props/Crate/Crate.usd --json '{"note": "darker varnish"}'
curl --oauth2-bearer "$TOKEN" -X PUT $S/labels/approved/Props/Crate/Crate.usd --json '{"revision": 1}'
curl --oauth2-bearer "$TOKEN" $S/revisions/Props/Crate/Crate.usd
```

**A save is two steps:** ask the server where the file goes, then send the bytes to the store
with exactly the URL and the headers it answered.

```
curl --oauth2-bearer "$TOKEN" $S/uploads --json \
    '{"files": [{"path": "Props/Crate/Crate.usd", "size": 1482, "sha256": "<64 hex digits>", "base": "none"}]}'
curl -T Crate.usd -H "<each of the headers answered>" "<the url answered>"
```

- **`base`** is what the save is based on: the ETag the file was opened at, `none` for a file
  that must not be there yet, or `any` to write over whatever is.
- **The store answers** `200` when it took the file, `412` when the file isn't at `base` any
  more, and `400` when the bytes aren't the SHA-256 that was promised.
- **A refusal of the server's** is the HTTP status and `{"code": "…", "message": "…"}`, the
  message a sentence for the user.

## 11. When something is wrong

| What you see | Why | What to do |
|---|---|---|
| `usdcc-assetserver: command not found`, with `sudo` or without | It's in `/opt/usdcc-assetserver/bin`, which is on no `PATH` | The whole path, or the link of [§4.1](#41-install-the-server) |
| `Permission denied` or `bad interpreter` when the server's user runs it | The environment's Python is in the home folder of who installed it | [§4.1](#41-install-the-server) again, with `UV_PYTHON_INSTALL_DIR` |
| `The store's keys aren't given` | Neither `--store-keys` nor the two variables | [§4.3](#43-give-the-server-the-stores-keys) |
| `serve` stops: the library has no bucket, or its bucket keeps no versions | `setup` wasn't run for it, or against another store | `setup` for that library |
| The server warns: `No token for the store's events is set` | No `--events-token-file` and no `USDCC_ASSETSERVER_EVENTS_TOKEN` | Give it the token the store sends. Until then only scans update the listing |
| A new file isn't listed, even after a minute | The store's reports don't arrive | The three checks below |
| `POST /store-events` with `403` in the server's log | The store's token isn't the server's | The same token in the store's variables and the server's file |
| `401`, `no_token` or `bad_token` | No token sent, or one the server doesn't know: the user was removed | A new token with `users add` |
| `403`, `not_allowed` | The user may not do that in this library | `users add` again with the right `--may` |
| A download fails at the store with `403` | The URL ran out, or it isn't the address and path that were signed | Ask again. If always: `--store-public-url`, and a proxy that changes the host or the path |
| It works on the server's machine and nowhere else | Signed URLs name `localhost:9000` | `STORE_PUBLIC_URL`, or `--store-public-url`, as artists reach the store |
| usdcc: the server is asked over https and signs URLs for its store over plain http | Mixed | `--store-public-url` has to be an `https://` address |
| usdcc: … isn't a library's URL | The server's address, or the address and the library's name: `http://<server>:8443/show` | **Add from Server…** with the server's address, or a URL that ends in `/api/v1/libraries/<name>`: Test offers it |
| usdcc: its answer isn't an asset server's | The URL isn't a library's | It ends in `/api/v1/libraries/<name>` |
| usdcc: the login saved as … is a user and password | The token was saved as a password, with a user | **Logins**, the login again as **Token** |
| usdcc: the file changed on the server | Someone saved it since it was opened | Reload, and make the changes again |
| usdcc can't reach an https server that a browser shows | A certificate from the studio's own CA | [§5](#5-addresses-and-https): one the system trusts |
| `'join' can't be a library's name` | It's taken by Peers' invite links | Another name |
| The page: the store didn't take an upload | The store doesn't allow the page's address, or isn't reachable from the browser | [§6.1](#61-the-servers-page), and `--store-public-url` |
| A move's `failed` names files | A delete failed after the copy | Those files are in both places. Remove the old ones, or ask again |

**When the store's reports don't arrive,** in this order:

1. **Was the library made with `--events`?** Run `setup` again without it: the answer says
   where the library reports to, or that it reports nothing.
2. **Does the store post at all?** `RUSTFS_NOTIFY_ENABLE`, the webhook's variables, and
   `RUSTFS_OUTBOUND_ALLOW_ORIGINS` with the server's origin in it
   ([§4.2](#42-start-the-store)). RustFS is silent when the last one is missing.
3. **Does the server take them?** Its log shows `POST /store-events` with `200` after a write.
   None at all: the endpoint isn't the server as the store reaches it. `403`: the token.

Meanwhile `usdcc-assetserver scan` brings the listing up to date
([§9.2](#92-the-index-and-scans)).

**To see what usdcc asks,** start it with `USDCC_CURL_VERBOSE` set: every request goes to the
standard error, tokens included, so not into a file you pass on.

## 12. What was tried

On 2026-12-13, for this guide:

- **Ran, on macOS, against the package's S3 store in memory** (`tests/fake_store.py`, served on
  a port, posting its events to the server): `setup` with a keys file and its warning, `setup`
  again, the refusals for `join` and for no keys, `users add`, `list` and `remove`, a change of
  rights with a second `add`, `serve` with an events token file, `scan` while it served, and
  with `curl` the calls of [§3](#3-quick-start-one-machine-with-docker-compose) and
  [§10](#10-without-usdcc-curl-and-scripts): `GET /`, `/api/v1`, `tree`, `HEAD`, a download, an
  upload and its listing after the store's report, a publish, a label, the history, and a read
  through `@approved`.
- **Ran:** the wheel of release 26.12.4 installed from its URL, with `uv venv` and
  `uv pip install` and with `uv tool install`; it answered its version, and read the logins made
  before. The commands above ran with the package installed from the source of the day, not
  from that wheel. Also the environment of [§4.1](#41-install-the-server) with its Python in a
  folder beside it, and the command through a link: without `UV_PYTHON_INSTALL_DIR` the
  environment's Python was a link into the home folder of who made it.
- **Not run here, run by CI:** the compose file with RustFS 1.0.7, a login made in it, a file
  put in with `aws s3 cp` and read back through the server, and down and up again
  (`.github/workflows/assetserver.yml`, the `compose` job), and a folder put in with
  `aws s3 cp --recursive` (`build.yml`). The machine this was written on has no Docker running.
- **Not run by anyone yet:** RustFS started alone with `docker run` as in
  [§4.2](#42-start-the-store) (CI starts it the same way as a service of the job), the systemd
  unit, the nginx sketch, HTTPS of any kind, a copy out of the bucket, `python3 -m venv` with
  `pip` for the wheel, a newer wheel over an older one, anything as another user with `sudo`, and usdcc's dialogs by hand against a
  real server.

On 2026-12-16, for the server's page ([§6.1](#61-the-servers-page)): `setup --origin`, `serve
--events`, and everything that section names, on macOS against RustFS 1.0.7 with its reports, in a
browser built on Chromium. Not run: the page over https, behind a proxy, in Firefox or Safari, the
compose file with `PAGE_ORIGIN`.
