# A library for the usdcc:// protocol's test against a real asset server

`shots/` and `chars/` are put into the library `show` of an asset server on RustFS by the Linux
job of `.github/workflows/build.yml`, with an S3 tool, and read back through `usdcc://` by
`assets_assetserver_against_a_real_server` (tests/assets_net_test.cpp). This page isn't put there.

One file has a space in its name, on purpose, and the two `.txt` files end without a newline, so they're
the same bytes on every system.
