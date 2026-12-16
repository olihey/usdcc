// Hashes a file on a thread of its own, so the page goes on answering. Sent {file}, it answers
// {done} as it goes, in bytes, and then {sha256}, or {error}.

import { Sha256 } from "./sha256.js";

const PIECE = 4 * 1024 * 1024;

self.addEventListener("message", async ({ data: { file } }) => {
  try {
    const hash = new Sha256();
    for (let at = 0; at < file.size; at += PIECE) {
      hash.update(new Uint8Array(await file.slice(at, at + PIECE).arrayBuffer()));
      self.postMessage({ done: Math.min(file.size, at + PIECE) });
    }
    self.postMessage({ sha256: hash.hex() });
  } catch {
    // A file that was changed or removed after it was chosen can't be read.
    self.postMessage({ error: "The file can't be read. Was it changed or moved since?" });
  }
});
