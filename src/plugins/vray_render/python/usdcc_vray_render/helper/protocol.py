"""The pipes between usdcc and the V-Ray helper process (docs/done/VRAY_RENDER.md section 4).

Commands go to the helper's stdin, one JSON object per line: {"cmd": name, ...}.

Events come back on its stdout, each a JSON header line {"ev": name, ...},
followed by "size" bytes of payload when the header has "size" (an image's
pixels: "format" says which, "rgba32f" for linear float RGBA, the default
"rgba8" for 8-bit RGBA already in display colors). Standard library only: both the app's Python and the helper's
import this.
"""

import json


DEFAULT_LICENSE_PORT = 30304


def license_server_settings(text):
    """Settings > V-Ray > License server as vray.setLicenseServers()' keywords. The App SDK takes
    each server's host and port apart (serverName, serverPort), so "nas1:30304" given whole is
    looked up as a host name and never reached.

    `text` is up to three servers, separated by commas or semicolons, the first tried first:
    "host", "host:port", or "[IPv6]:port". The port is 30304 unless given. Empty: {}.
    Raises ValueError for a port that isn't a number from 1 to 65535, or a fourth server."""
    servers = [part.strip() for part in text.replace(";", ",").split(",") if part.strip()]
    if len(servers) > 3:
        raise ValueError("V-Ray takes at most three license servers, not %d" % len(servers))
    settings = {}
    for index, server in enumerate(servers):
        host, port = server, ""
        if server.startswith("["):  # [IPv6] or [IPv6]:port
            host, _, rest = server[1:].partition("]")
            port = rest[1:] if rest.startswith(":") else rest
        elif server.count(":") == 1:  # host:port; more colons is a bare IPv6 address
            host, _, port = server.partition(":")
        host = host.strip()
        if not host:
            raise ValueError("No host in license server %r" % server)
        port = port.strip()
        if port and not (port.isdigit() and 1 <= int(port) <= 65535):
            raise ValueError("The port of license server %r isn't a number from 1 to 65535" % server)
        suffix = str(index) if index else ""
        settings["serverName" + suffix] = host
        settings["serverPort" + suffix] = int(port) if port else DEFAULT_LICENSE_PORT
    return settings


def command(name, **fields):
    """The bytes for one command."""
    return (json.dumps(dict(fields, cmd=name)) + "\n").encode("utf-8")


def event(name, payload=None, **fields):
    """The bytes for one event, with an optional binary payload."""
    if payload is not None:
        fields["size"] = len(payload)
    header = (json.dumps(dict(fields, ev=name)) + "\n").encode("utf-8")
    return header + bytes(payload) if payload is not None else header


class EventReader:
    """Turns what arrives on the helper's stdout, in reads of any size, into
    (header, payload) pairs; payload is None for an event without one."""

    def __init__(self):
        self._buffer = bytearray()
        self._header = None  # read, waiting for its payload

    def feed(self, data):
        self._buffer += data
        events = []
        while True:
            if self._header is None:
                end = self._buffer.find(b"\n")
                if end < 0:
                    break
                line = bytes(self._buffer[:end])
                del self._buffer[: end + 1]
                if not line.strip():
                    continue
                header = json.loads(line)
                if "size" not in header:
                    events.append((header, None))
                    continue
                self._header = header
            size = self._header["size"]
            if len(self._buffer) < size:
                break
            payload = bytes(self._buffer[:size])
            del self._buffer[:size]
            events.append((self._header, payload))
            self._header = None
        return events
