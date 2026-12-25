// What this page wrote and removed, until the server's listing has it. The server hears of a change
// from the store, some seconds later, or only at the next scan when the store posts nothing
// (docs/done/ASSET_SERVER_WEB.md §2).

import { folderOf, nameOf } from "./dom.js";

// Each library's files, by path: {entry, was}. `entry` is null for one that was removed. `was` are
// the ETags the file had before: while the listing has one of those, it hasn't heard.
const files = new Map();
// Each library's removed folders.
const folders = new Map();

const of = (kept, library, make) => kept.get(library) || kept.set(library, make()).get(library);

function keep(library, path, entry, was) {
  const known = of(files, library, () => new Map());
  const before = known.get(path);
  known.set(path, { entry, was: [...(before ? [...before.was, before.entry?.etag] : []), was] });
}

// A file was written. `was` is its ETag before, undefined for one that wasn't there.
export function wrote(library, path, entry, was) {
  keep(library, path, { ...entry, name: nameOf(path), folder: false }, was);
  const gone = of(folders, library, () => new Set());
  for (let above = folderOf(path); above; above = folderOf(above)) gone.delete(above);
}

export const removedFile = (library, path, was) => keep(library, path, null, was);

export function removedFolder(library, path) {
  const known = of(files, library, () => new Map());
  for (const file of known.keys()) if (file.startsWith(path + "/")) known.delete(file);
  of(folders, library, () => new Set()).add(path);
}

const inOrder = (a, b) => (a.name < b.name ? -1 : a.name > b.name ? 1 : Number(b.folder) - Number(a.folder));

const keyed = (listed) => new Map(listed.map((entry) => [(entry.folder ? "d" : "f") + entry.name, entry]));

// Forgets what an answer of the server's has. Only for a listing that was just answered: one that's
// older, or not there yet, would bring back what was removed. `whole` is whether that was all of
// the folder, and not a page of it or the files with a label.
export function heard(library, folder, listed, whole) {
  const known = files.get(library) || new Map();
  const gone = folders.get(library) || new Set();
  const here = keyed(listed);
  for (const path of [...gone]) {
    if (whole && folderOf(path) === folder && !here.has("d" + nameOf(path))) gone.delete(path);
  }
  for (const [path, { entry, was }] of [...known]) {
    if (folderOf(path) !== folder) continue;
    const now = here.get("f" + nameOf(path));
    // The listing has this change, or one after it.
    if (now ? !was.includes(now.etag) : whole && !entry) known.delete(path);
  }
}

// A folder's entries as they are, from those the server listed. One by a label gets no file added,
// as what was just written has none.
export function merged(library, folder, listed, label = "") {
  const here = keyed(listed);
  for (const path of folders.get(library) || []) if (folderOf(path) === folder) here.delete("d" + nameOf(path));
  const inside = folder ? folder + "/" : "";
  for (const [path, { entry }] of files.get(library) || []) {
    if (!path.startsWith(inside)) continue;
    const [name, ...below] = path.slice(inside.length).split("/");
    if (below.length) {
      if (entry && !here.has("d" + name)) here.set("d" + name, { name, folder: true });
      continue;
    }
    const now = here.get("f" + name);
    if (!entry) here.delete("f" + name);
    else if (now || !label) here.set("f" + name, { ...entry, labels: now ? now.labels : entry.labels });
  }
  return [...here.values()].sort(inOrder);
}

// What labels a file has that the listing may not have at all yet, each with its newest revision.
export function labelled(library, path, labels) {
  const entry = files.get(library)?.get(path)?.entry;
  if (entry) entry.labels = Object.keys(labels).length ? labels : undefined;
}

// The file as this page wrote it last, if the listing hasn't caught up.
export const entryOf = (library, path) => files.get(library)?.get(path);

// Whether nothing is known to be at the path any more.
export function isGone(library, path) {
  const known = files.get(library)?.get(path);
  if (known) return known.entry === null;
  const gone = folders.get(library) || new Set();
  for (let above = folderOf(path); above; above = folderOf(above)) if (gone.has(above)) return true;
  return false;
}

// Whether there's a folder that only this page knows of yet.
export const hasFolder = (library, folder) =>
  [...(files.get(library) || [])].some(([path, { entry }]) => entry && path.startsWith(folder + "/"));
