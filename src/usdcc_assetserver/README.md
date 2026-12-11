# usdcc_assetserver

The asset server of [usdcc](https://github.com/olihey/usdcc): libraries of assets kept in an S3
store, read and written through URLs the server signs. The plan is
[docs/ASSET_SERVER.md](https://github.com/olihey/usdcc/blob/master/docs/ASSET_SERVER.md), and how
it's built
[docs/ASSET_SERVER_IMPLEMENTATION.md](https://github.com/olihey/usdcc/blob/master/docs/ASSET_SERVER_IMPLEMENTATION.md).

**So far it makes libraries, and nothing serves them yet.** What's here: the signing, the
server's side of the store, and `usdcc-assetserver setup`. The server itself (`serve`) is next.

Python 3.13 or newer. One dependency, `httpx`.

## A library

A library is one bucket of the store, with its versions kept and its changes reported.

```
usdcc-assetserver setup --store http://127.0.0.1:9000 --library show \
    --store-keys /etc/usdcc-assetserver/keys.json \
    --events arn:rustfs:sqs:us-east-1:primary:webhook
```

- **`--store`** is the store's S3 address as this machine reaches it: a scheme, a host and
  maybe a port, with no path. A signed URL signs the store's own path, so the store needs a
  host name or a port to itself.
- **`--library`** is 3 to 63 lowercase letters, digits and `-`. It's the bucket's name and the
  name in a path: `usdcc://show/Props/Crate/Crate.usd`. Not `join`, which is an invite link of
  Peers.
- **`--store-keys`** is a JSON file only the server's user can read:
  `{"access_key": "…", "secret_key": "…"}`. Without it the keys are read from
  `USDCC_ASSETSERVER_STORE_ACCESS_KEY` and `USDCC_ASSETSERVER_STORE_SECRET_KEY`. They're never
  an argument.
- **`--events`** is the store's own name for where it posts changes. Without it a new bucket
  reports nothing.
- Doing it again changes nothing: a library made before keeps where it reports to when
  `--events` is left out. What `setup` says at the end is what the store answers, not what was
  asked of it.

## The store

Any S3 store that does what
[docs/ASSET_SERVER.md §4.1](https://github.com/olihey/usdcc/blob/master/docs/ASSET_SERVER.md)
lists. [RustFS](https://github.com/rustfs/rustfs) 1.0.7 is the one this is tried with, and
`compose.yaml` here starts it. Nothing of RustFS's own is in the code.

What RustFS needs set for its changes to reach the server, as environment variables when it
starts (`primary` is a name of your choosing, and part of `--events`):

| Variable | Value |
|---|---|
| `RUSTFS_NOTIFY_ENABLE` | `true` |
| `RUSTFS_NOTIFY_WEBHOOK_ENABLE_PRIMARY` | `on` |
| `RUSTFS_NOTIFY_WEBHOOK_ENDPOINT_PRIMARY` | `http://<the server>:8443/store-events` |
| `RUSTFS_NOTIFY_WEBHOOK_AUTH_TOKEN_PRIMARY` | A token the server checks |
| `RUSTFS_OUTBOUND_ALLOW_ORIGINS` | `http://<the server>:8443` |

The last one is easy to miss: RustFS posts to no address on its own machine or network unless
its origin is in that list, and says nothing when it doesn't.

## Tests

```
python -m unittest discover -s tests
```

- **With nothing else,** they run against an S3 store in memory (`tests/fake_store.py`) and
  AWS's published signatures.
- **With `boto3` installed** (`pip install -r tests/requirements.txt`), the signed URLs are also
  compared with the AWS SDK's.
- **With a store named,** the same tests of the store run against it too, each in a bucket of
  its own that's removed after:

  | Variable | Value |
  |---|---|
  | `USDCC_ASSETSERVER_TEST_STORE` | `http://127.0.0.1:9000` |
  | `USDCC_ASSETSERVER_TEST_STORE_ACCESS_KEY`, `…_SECRET_KEY` | An account that may make and remove buckets |
  | `USDCC_ASSETSERVER_TEST_EVENTS` | `arn:rustfs:sqs:us-east-1:primary:webhook` |
  | `USDCC_ASSETSERVER_TEST_EVENTS_PORT` | The port the store's webhook posts to on this machine |

  The last two are for the tests of the store's events; without them those are skipped.
- **A store that isn't RustFS** can hold libraries once these pass against it.

`ruff check` and `ruff format --check` in this folder, with the settings in `pyproject.toml`.
