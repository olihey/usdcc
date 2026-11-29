# The relay

The relay connects usdcc programs that can't reach each other: two homes, a home and the
office, a freelancer and a studio. It is a small program you run on a server that both sides
can reach. It passes on what they say without being able to read it.

!!! tip "Just want to set one up?"
    [Run a relay](render-network-howto.md#run-a-relay) and
    [render with machines on another network](render-network-howto.md#render-with-machines-on-another-network)
    are step by step.

## Do you need one?

A room in usdcc is hosted by one program, and the others connect to it. That works when they
can reach the host:

| The others are | They reach the host by | Relay |
|---|---|---|
| On the same machine | The room's link | Not needed |
| On the same network (office, studio) | The room's link, or finding the room | Not needed |
| On another network, with a VPN, Tailscale or a forwarded port to the host | The room's link, with an address they can reach | Not needed |
| On another network, both behind routers | Nothing: a router lets nobody in | **Needed** |

The last row is the usual one for people working from home. A router lets connections out,
not in, so neither side can connect to the other. With a relay, both connect *out* to it,
and it passes the bytes between them.

The relay works for every kind of room: chat rooms in the Peers panel, render rooms
(**Render > Swarm**), and rooms a `usdcc_node` joins.

## How it works

![Host Render Queue, through the relay](images/relay-host-dialog.png){ width="460" align=right }

1. You set the relay's address in **Settings > Peers > Relay**.
2. You host a room and tick **Through the relay, for people on other networks**.
   usdcc connects out to the relay and gets a room there. The room's invite link names
   the relay:

   ```text
   usdcc://join?relay=wss://relay.studio.example/r/qn354jfbyn#k=…&s=…
   ```

3. You send the link. Whoever joins with it connects out to the relay too, and the relay
   passes what each side sends to the other.

What the relay can and can't do:

- **It can't read anything.** Every message is encrypted between your usdcc and each
  member, before it reaches the relay. The part of the link after `#` (the host's key and
  the invitation's secret) is never sent to the relay.
- **It can't pretend to be you.** The link holds your program's key, and a member checks it.
- **It keeps nothing.** No accounts, no database, no files. It logs when rooms open and
  close and how many bytes went through, nothing else:

  ```text
  INFO Relaying on 0.0.0.0 port 8443
  INFO Room qn354jfbyn opened by a host at 203.0.113.7
  INFO A member at 198.51.100.24 joined room qn354jfbyn (1 in it)
  INFO A member left room qn354jfbyn (0 in it)
  INFO Room qn354jfbyn closed after 67 s: 2133038 bytes from members, 7881 to them
  ```

- **A room through the relay is invite-only.** Nobody can find it; the link is the only way
  in.
- **The room lasts as long as its host.** When the host closes the room or quits, the room
  on the relay is gone. If the relay restarts, the host gets the same room back, so the
  link keeps working, and the members reconnect by themselves.

## Running it

The relay is part of `usdcc_peers`, a Python package that ships with usdcc and needs neither
usdcc nor Qt. It runs on any machine with Python 3.10 or later: a small cloud server is
plenty.

### Install

The package is in usdcc's folder, under `tools/usdcc_peers` (on macOS, in
`usdcc.app/Contents/Resources/tools/usdcc_peers`). Copy that folder to the server and
install it:

```bash
pip install ./usdcc_peers
```

This also gives the command `usdcc-relay`.

### Start

Make a token, so only your people can open rooms on it, then start the relay:

```bash
openssl rand -hex 16 > relay.token
```

```bash
usdcc-relay --port 8443 --token-file relay.token
```

`python -m usdcc_peers.relay` does the same as `usdcc-relay`.

| Option | Does | Default |
|---|---|---|
| `--port <port>` | The port it listens on | `8443` |
| `--address <address>` | Where it listens | Every address |
| `--token-file <file>` | A file with the token a host needs to open a room. Without it, anyone can | No token |
| `--certfile <file>`, `--keyfile <file>` | A TLS certificate chain (the relay's, then its CA's) and its key, for `wss://` without a reverse proxy | No TLS |
| `--max-members <n>` | Members per room | `50` |
| `--max-rooms <n>` | Rooms at once | `10000` |
| `--max-frame-mb <MB>` | The largest single message | `8` |
| `--max-mb-per-second <MB>` | Data per room, averaged over a second | `32` |
| `--log-level debug\|info\|warning\|error` | How much it logs | `info` |

The token protects *hosting* only. Joining a room needs its link, whose secret the relay
never sees.

### With Docker

The package comes with a `Dockerfile` that runs the relay by default:

```bash
docker build -t usdcc-peers ./usdcc_peers
```

```bash
docker run -d --name usdcc-relay -p 8443:8443 -v /srv/relay:/data usdcc-peers usdcc-relay --port 8443 --token-file /data/relay.token
```

Put `relay.token` in `/srv/relay` on the server first.

### `ws://` or `wss://`

Your messages are encrypted either way, so a plain `ws://` relay doesn't expose what people
say. `wss://` adds TLS on top, which passes company proxies and firewalls more easily and
keeps the room ids from onlookers. For a relay on the internet, use `wss://`:

- **Behind an HTTPS reverse proxy** (Caddy, nginx, Traefik) that forwards WebSocket
  connections to the relay's port. The proxy handles the certificate. With Caddy, which
  gets the certificate by itself, the whole `Caddyfile` is:

  ```text
  relay.studio.example {
      reverse_proxy 127.0.0.1:8443
  }
  ```

  Start the relay with `--address 127.0.0.1` then, so only the proxy reaches it.
- **Or with its own certificate:** `--certfile fullchain.pem --keyfile privkey.pem`. Give the
  whole chain, the relay's certificate and then its CA's: Windows doesn't trust a relay that
  sends its own certificate alone.

The address in usdcc is then `wss://relay.studio.example`.

### Checking it

```bash
curl https://relay.studio.example/health
```

answers `ok` when the relay is up.

## Setting it up in usdcc

![Settings > Peers, searched for "relay"](images/relay-settings.png)

In **Edit > Settings... > Peers > Rooms**:

| Setting | What goes in |
|---|---|
| **Relay** | The relay's address: `wss://relay.studio.example`, or `ws://<address>:8443` |
| **Relay token** | The contents of the relay's token file, if it has one |

Only whoever *hosts* a room through the relay needs these. People who join need only the
link.

Once **Relay** is set, **Host…** in the Peers panel and in the Swarm panel has
**Through the relay, for people on other networks**. Ticked, the room is invite-only, and
its link is copied to the clipboard as soon as the relay has given the room an id.

To join, the others choose **Join…** and paste the link.

## Nodes and queues through the relay

- **`usdcc_node serve`** joins a room through the relay as it joins any other: pass the
  relay link to `--join`. It needs no relay settings of its own.
- **`usdcc_node queue`** can't host through a relay. Host the queue on a machine your nodes
  reach, or let it `--join` a room someone hosts through the relay.
- **Everything travels through the relay:** scenes to the nodes, and every rendered image
  back. A 4K EXR is tens of megabytes; a shot is many of them. Size the server's bandwidth
  for that, and raise `--max-mb-per-second` if one room needs more than 32 MB/s.

## Limits

- **One relay is one process.** It forwarded for 100 rooms of five people each within
  50 ms in testing. For more, run a second relay with its own address.
- **A room's guests** (a web page watching a viewport broadcast) can't come through the
  relay yet. They need to reach the host directly.
- **No public relay is run for you.** You or your studio runs one.

## When something goes wrong

| What you see | Why, and what to do |
|---|---|
| A toast: *<room>: the relay* | usdcc lost the relay, or the relay refused it. The toast says why; usdcc keeps trying |
| The toast says the token is missing or wrong | **Relay token** doesn't match the relay's token file |
| *Settings > Peers > Relay isn't a ws:// or wss:// URL* | Write the address with `ws://` or `wss://` in front |
| *No such room on this relay* | The host closed the room, or quit. Ask for a new link |
| *The room is full* | The room has `--max-members` members already |
| No **Through the relay** box in **Host…** | **Settings > Peers > Relay** is empty |
| `wss://` fails on Windows only | The relay sends its certificate without its CA's. Use the full chain, or a reverse proxy |
