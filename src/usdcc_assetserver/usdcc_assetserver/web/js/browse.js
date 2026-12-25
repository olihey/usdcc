// Libraries and their folders: the tree, the listing with the Open dialog's columns and words
// (docs/in-progress/ASSET_PICKER.md), and the details of what's chosen.

import * as api from "./api.js";
import { button, count, el, fill, folderOf, icon, join, nameOf, size, when } from "./dom.js";
import { atMost, labelMenu, labelMenuForMany, publishFiles } from "./labels.js";
import * as recent from "./recent.js";
import { kindOf, libraryInfo, may, readable, readLabels, state } from "./state.js";
import { ask, chip, copy, failed, menu, toast } from "./ui.js";
import { droppedFiles, upload } from "./upload.js";

const PAGE = 500;

// The address of a folder, or of a file in it.
export function addressOf(library, path = "", file = "") {
  const place = [library, ...path.split("/").filter(Boolean)].map(encodeURIComponent).join("/");
  return `#/${place}${file ? `?file=${encodeURIComponent(file)}` : ""}`;
}

export function placeOf(hash) {
  const [place, query = ""] = hash.replace(/^#\/?/, "").split("?");
  let names = [];
  try {
    names = place.split("/").filter(Boolean).map(decodeURIComponent);
  } catch {
    // An address that was cut off: the libraries are shown.
  }
  return { library: names[0] || "", folder: names.slice(1).join("/"), file: new URLSearchParams(query).get("file") || "" };
}

// What the page shows. One of them, as there's one page.
const view = {
  library: "",
  folder: "",
  label: "",
  listed: [],
  next: "",
  chosen: new Set(),
  // The row a range is chosen from, and the one the arrow keys go on from.
  anchor: "",
  asked: 0,
  parts: null,
  say: () => {},
};

// The folders opened in the tree, each with its folders once they're asked for.
const opened = new Map();
const keyOf = (library, folder) => `${library}/${folder}`;

export async function showBrowse(main, place, say) {
  view.say = say;
  if (!view.parts?.root.isConnected) build(main);
  const moved = place.library !== view.library || place.folder !== view.folder;
  if (place.library !== view.library) {
    view.label = "";
    if (place.library && libraryInfo(place.library)) readLabels(place.library).then(drawLabels, () => {});
  }
  view.library = place.library;
  view.folder = place.folder;
  if (moved || !view.listed.length) {
    view.chosen = new Set(place.file ? [place.file] : []);
    view.anchor = place.file;
    openTo(place.library, place.folder);
    await list();
  } else {
    const chosen = place.file ? [place.file] : [];
    if (view.chosen.size !== 1 || !view.chosen.has(place.file)) {
      view.chosen = new Set(chosen);
      drawRows();
    }
  }
  drawDetails();
}

function build(main) {
  const parts = {
    tree: el("div.tree", { role: "tree", "aria-label": "Libraries" }),
    crumbs: el("nav.crumbs", { "aria-label": "Folder" }),
    label: el("select", { title: "Lists only the files with this label on a revision" }),
    tools: el("div.toolbar"),
    rows: el("tbody"),
    below: el("div"),
    details: el("div.details"),
  };
  parts.label.addEventListener("change", () => {
    view.label = parts.label.value;
    view.chosen.clear();
    list();
    drawDetails();
  });
  const heads = [["Name", ""], ["Size", ".num"], ["Modified", ".wide"], ["Labels", ""]];
  const table = el("table.list", {}, el("thead", {}, el("tr", {}, heads.map(([name, look]) => el(`th${look}`, {}, name)))), parts.rows);
  parts.list = el(
    "section.list-pane",
    {},
    el("div.toolbar", {}, parts.crumbs, el("span.grow"), parts.label),
    parts.tools,
    el("div.scroll", {}, table, parts.below),
  );
  parts.side = el("section.details-pane", { "aria-label": "Details" }, el("div.scroll", {}, parts.details));
  parts.root = el("div.browse", {}, el("section.tree-pane", {}, el("div.scroll", {}, parts.tree)), parts.list, parts.side);
  parts.list.addEventListener("keydown", onKey);
  acceptDrops(parts.list);
  view.parts = parts;
  view.library = "";
  view.folder = "";
  view.listed = [];
  opened.clear();
  fill(main, parts.root);
  drawTree();
}

// --- The tree ---

function openTo(library, folder) {
  if (!library) return;
  let above = "";
  const places = [""];
  for (const name of folder.split("/").filter(Boolean)) places.push((above = join(above, name)));
  // The folder shown isn't opened itself, only those it's in.
  if (places.length > 1) places.pop();
  for (const place of places) if (!opened.has(keyOf(library, place))) openFolder(library, place);
  drawTree();
}

async function openFolder(library, folder) {
  const key = keyOf(library, folder);
  // What was known of it is shown until the answer is there.
  const asked = { ...(opened.get(key) || { names: null, more: false }) };
  opened.set(key, asked);
  drawTree();
  try {
    // Files and folders are listed together by name, so a page may have few folders or none.
    const found = await api.tree(library, folder, { limit: PAGE });
    asked.names = recent
      .merged(library, folder, found.entries)
      .filter((entry) => entry.folder)
      .map((entry) => entry.name);
    asked.more = !!found.next;
  } catch {
    // The listing says why, when the folder is opened there.
    opened.delete(key);
  }
  drawTree();
}

function drawTree() {
  const rows = [];
  const add = (library, folder, depth) => {
    const key = keyOf(library, folder);
    const open = opened.get(key);
    const twist = button("", (event) => {
      event.stopPropagation();
      if (open) {
        opened.delete(key);
        drawTree();
      } else openFolder(library, folder);
    }, { look: "twist", sign: "chevron", title: open ? "Close" : "Open" });
    if (open) twist.classList.add("open");
    if (open?.names && !open.names.length && !open.more) twist.classList.add("none");
    const row = el(
      "div.tree-row",
      { role: "treeitem", title: folder || library, onclick: () => (location.hash = addressOf(library, folder)) },
      twist,
      icon(folder ? "folder" : "library"),
      el("span.name", {}, folder ? nameOf(folder) : library),
    );
    row.style.paddingLeft = `${4 + depth * 14}px`;
    if (library === view.library && folder === view.folder) row.classList.add("current");
    rows.push(row);
    if (!open) return;
    for (const name of open.names || []) add(library, join(folder, name), depth + 1);
    if (open.more) rows.push(el("div.tree-more", {}, "More in the list"));
  };
  for (const { name } of readable()) add(name, "", 0);
  if (!rows.length) rows.push(el("div.empty", {}, "No library to read"));
  fill(view.parts.tree, rows);
}

// --- The listing ---

const entries = () => recent.merged(view.library, view.folder, view.listed, view.label);

async function list(after = "") {
  const { parts, library, folder, label } = view;
  const asked = (view.asked += 1);
  if (!after) {
    view.listed = [];
    view.next = "";
    fill(parts.rows);
  }
  drawCrumbs();
  drawLabels();
  drawTree();
  drawTools();
  if (!library) {
    drawLibraries();
    return;
  }
  fill(parts.below, el("div.empty", {}, "Loading…"));
  try {
    const found = await api.tree(library, folder, { after, label, limit: PAGE });
    // Another folder was opened while this one was asked for.
    if (asked !== view.asked) return;
    view.listed = [...view.listed, ...found.entries];
    view.next = found.next || "";
    recent.heard(library, folder, view.listed, !view.next && !label);
  } catch (failure) {
    if (asked !== view.asked) return;
    if (failure.code !== "not_found" || !recent.hasFolder(library, folder)) {
      fill(parts.below, el("div.empty.bad", {}, failure.message));
      view.say("");
      return;
    }
    // A folder this page has just made, which the server hasn't heard of.
  }
  drawRows();
  // A file that's named in the address may be on a page that isn't listed yet.
  drawDetails();
}

const refresh = async () => {
  const open = [...opened.keys()];
  await list();
  for (const key of open) {
    const at = key.indexOf("/");
    if (opened.has(key)) openFolder(key.slice(0, at), key.slice(at + 1));
  }
};

function drawLibraries() {
  const rows = readable().map(({ name, rights }) =>
    el("tr.selectable", { tabIndex: 0, onclick: () => (location.hash = addressOf(name)), onkeydown: (event) => event.key === "Enter" && (location.hash = addressOf(name)) },
      el("td.name", {}, icon("library"), name), el("td.num", {}, ""), el("td.wide", {}, ""), el("td", {}, rights.includes("write") ? "" : "read only")));
  fill(view.parts.rows, rows);
  fill(view.parts.below, rows.length ? null : el("div.empty", {}, "Your login may read no library yet. Who runs the server can give it one."));
  view.say(count(rows.length, "library", "libraries"));
}

function drawCrumbs() {
  const steps = [el("a", { href: "#/" }, "Libraries")];
  if (view.library) steps.push(" / ", el("a", { href: addressOf(view.library) }, view.library));
  let above = "";
  for (const name of view.folder.split("/").filter(Boolean)) {
    above = join(above, name);
    steps.push(" / ", el("a", { href: addressOf(view.library, above) }, name));
  }
  fill(view.parts.crumbs, steps);
}

function drawLabels() {
  const { label } = view.parts;
  const kinds = state.labels.get(view.library)?.labels || [];
  fill(label, el("option", { value: "" }, "Any Label"), kinds.map((kind) => el("option", { value: kind.name }, kind.name)));
  label.value = view.label;
  label.classList.toggle("hidden", !view.library);
}

function drawTools() {
  const { library, folder } = view;
  const write = library && may(library, "write");
  const chosen = [...view.chosen];
  const files = chosenFiles();
  fill(
    view.parts.tools,
    write && button("Upload…", (event) => uploadMenu(event.currentTarget), { sign: "upload" }),
    write && button("Publish…", () => publish(files), { disabled: !files.length, title: "Makes the files chosen their next revision" }),
    library && button("Label", (event) => labelChosen(event.currentTarget), { disabled: !files.length, title: "Labels on the newest revision of the files chosen" }),
    write && button("Remove…", removeChosen, { sign: "trash", look: "danger", disabled: !chosen.length }),
    el("span.grow"),
    library && button("", () => upFolder(), { look: "flat", sign: "chevron", title: "The folder above", disabled: !folder }),
    button("", refresh, { look: "flat", sign: "reload", title: "Reload" }),
  );
  const up = view.parts.tools.querySelector('[title="The folder above"] .icon');
  if (up) up.style.transform = "rotate(180deg)";
  view.parts.tools.classList.toggle("hidden", !library);
}

const upFolder = () => (location.hash = addressOf(view.library, folderOf(view.folder)));

function drawRows() {
  const shown = entries();
  const names = new Set(shown.map((entry) => entry.name));
  for (const name of view.chosen) if (!names.has(name) && !view.next) view.chosen.delete(name);
  fill(view.parts.rows, shown.map(row));
  const folders = shown.filter((entry) => entry.folder).length;
  const files = shown.length - folders;
  const below = [];
  if (view.next) below.push(el("div.more-row", {}, button("Show More", () => list(view.next))));
  else if (!shown.length) {
    below.push(el("div.empty", {}, view.label ? `No files with ${view.label} here` : may(view.library, "write") ? "Nothing here. Drop files to upload them." : "Nothing here"));
  }
  fill(view.parts.below, below);
  drawTools();
  const what = `${count(folders, "folder")}, ${count(files, "file")}`;
  view.say((view.next ? `The first ${what}: there are more` : view.label ? `${what} with ${view.label}` : what) +
    (view.chosen.size > 1 ? `, ${view.chosen.size} chosen` : ""));
}

function row(entry) {
  const { name } = entry;
  const labels = Object.entries(entry.labels || {}).map(([label, revision]) => chip(kindOf(view.library, label), label, ` → ${revision}`));
  const made = el(
    "tr.selectable",
    { tabIndex: view.anchor === name ? 0 : -1 },
    el("td.name", { title: name }, icon(entry.folder ? "folder" : "file"), name),
    el("td.num", {}, entry.folder ? "" : size(entry.size)),
    el("td.wide", {}, entry.folder ? "" : when(entry.time)),
    el("td", {}, labels),
  );
  made.dataset.name = name;
  if (view.chosen.has(name)) made.classList.add("selected");
  made.setAttribute("aria-selected", String(view.chosen.has(name)));
  made.addEventListener("click", (event) => choose(name, event));
  made.addEventListener("dblclick", () => openEntry(entry));
  made.addEventListener("contextmenu", (event) => {
    event.preventDefault();
    if (!view.chosen.has(name)) choose(name, {});
    rowMenu({ x: event.clientX, y: event.clientY }, entry);
  });
  return made;
}

function openEntry(entry) {
  if (entry.folder) location.hash = addressOf(view.library, join(view.folder, entry.name));
}

function choose(name, { shiftKey = false, ctrlKey = false, metaKey = false }) {
  const names = entries().map((entry) => entry.name);
  if (shiftKey && view.anchor) {
    const [from, to] = [names.indexOf(view.anchor), names.indexOf(name)].sort((a, b) => a - b);
    view.chosen = new Set(names.slice(Math.max(0, from), to + 1));
  } else if (ctrlKey || metaKey) {
    if (!view.chosen.delete(name)) view.chosen.add(name);
    view.anchor = name;
  } else {
    view.chosen = new Set([name]);
    view.anchor = name;
  }
  afterChoosing(name);
}

function afterChoosing(name) {
  for (const made of view.parts.rows.children) {
    const on = view.chosen.has(made.dataset.name);
    made.classList.toggle("selected", on);
    made.setAttribute("aria-selected", String(on));
    made.tabIndex = made.dataset.name === name ? 0 : -1;
    if (made.dataset.name === name) made.focus({ preventScroll: false });
  }
  const only = view.chosen.size === 1 ? [...view.chosen][0] : "";
  const file = only && entries().some((entry) => entry.name === only && !entry.folder) ? only : "";
  // The address has the file without another step back for every row clicked.
  history.replaceState(null, "", addressOf(view.library, view.folder, file));
  drawTools();
  drawDetails();
}

function onKey(event) {
  if (!view.library || event.target.closest("input, select, button, a")) return;
  const names = entries().map((entry) => entry.name);
  const at = names.indexOf(event.target.dataset?.name ?? view.anchor);
  if (event.key === "ArrowDown" || event.key === "ArrowUp") {
    const name = names[Math.max(0, Math.min(names.length - 1, at + (event.key === "ArrowDown" ? 1 : -1)))];
    if (!name) return;
    if (event.shiftKey) {
      view.chosen.add(name);
      afterChoosing(name);
    } else choose(name, {});
  } else if (event.key === "Enter") {
    const entry = entries().find((one) => one.name === names[at]);
    if (entry) openEntry(entry);
  } else if (event.key === "Backspace" && view.folder) upFolder();
  else if (event.key === "Delete" && view.chosen.size && may(view.library, "write")) removeChosen();
  else if (event.key === "a" && (event.metaKey || event.ctrlKey)) {
    view.chosen = new Set(names);
    afterChoosing(names[at]);
  } else return;
  event.preventDefault();
}

const chosenFiles = () =>
  entries().filter((entry) => !entry.folder && view.chosen.has(entry.name)).map((entry) => join(view.folder, entry.name));

function rowMenu(at, entry) {
  const path = join(view.folder, entry.name);
  const one = view.chosen.size === 1;
  const write = may(view.library, "write");
  const files = chosenFiles();
  menu(at, [
    one && entry.folder && { text: "Open", onclick: () => openEntry(entry) },
    one && !entry.folder && { text: "Download", onclick: () => download(view.library, path) },
    one && { text: "Copy Path", onclick: () => copy(`usdcc://${view.library}/${path}`) },
    write && { text: "Publish…", disabled: !files.length, onclick: () => publish(files) },
    { text: "Label…", disabled: !files.length, onclick: () => labelChosen(at) },
    write && null,
    write && { text: "Remove…", onclick: removeChosen },
  ].filter((item) => item !== false));
}

// --- What's done with files ---

async function download(library, path) {
  try {
    const { files } = await api.urls(library, [path], true);
    if (!files.length) throw new Error(`'${path}' isn't there any more`);
    // The store says it's a file to save, so the page stays.
    location.assign(files[0].url);
  } catch (failure) {
    failed(failure);
  }
}

async function publish(files) {
  if (await publishFiles(view.library, files)) drawDetails();
}

const labelChosen = (at) => labelMenuForMany(at, view.library, chosenFiles(), changedLabels);

// The server lists a file's new labels at once, but not for a file it hasn't heard of.
async function changedLabels() {
  const { library, folder } = view;
  const unheard = chosenFiles().filter((path) => recent.entryOf(library, path)?.entry);
  try {
    await atMost(8, unheard, async (path) => {
      const { labels } = await api.history(library, path);
      recent.labelled(library, path, Object.fromEntries(Object.entries(labels).map(([name, on]) => [name, on[0]])));
    });
  } catch (failure) {
    failed(failure);
  }
  if (library !== view.library || folder !== view.folder) return;
  await list();
  drawDetails();
}

async function removeChosen() {
  const { library, folder } = view;
  const going = entries().filter((entry) => view.chosen.has(entry.name));
  if (!going.length) return;
  const files = going.filter((entry) => !entry.folder);
  const folders = going.filter((entry) => entry.folder);
  const named = (some, one) => (some.length === 1 ? some[0].name : count(some.length, one));
  const what = [
    folders.length && `${named(folders, "folder")} with everything in ${folders.length === 1 ? "it" : "them"}`,
    files.length && named(files, "file"),
  ].filter(Boolean).join(" and ");
  const lines = [`${what} will be removed.`];
  const labelled = files.filter((entry) => entry.labels);
  for (const entry of labelled.slice(0, 5)) {
    lines.push(`${entry.name} has ${Object.entries(entry.labels).map(([label, revision]) => `${label} on revision ${revision}`).join(", ")}.`);
  }
  if (labelled.length > 5) lines.push(`${labelled.length - 5} more have labels.`);
  lines.push("Paths pinned to a revision still read. The store keeps every version, but this page can't bring one back.");
  if (!(await ask("Remove", lines, "Remove", "danger"))) return;
  try {
    const started = await api.remove(library, going.map((entry) => join(folder, entry.name)));
    let done = started;
    while (done.state === "running") {
      view.say(`Removing ${done.removed} of ${count(done.files, "file")}…`);
      await new Promise((resolve) => setTimeout(resolve, 250));
      done = await api.removing(library, started.id);
    }
    const left = done.failed.map((one) => one.path);
    for (const entry of going) {
      const path = join(folder, entry.name);
      if (left.some((one) => one === path || one.startsWith(path + "/"))) continue;
      if (entry.folder) recent.removedFolder(library, path);
      else recent.removedFile(library, path, entry.etag);
    }
    if (done.state === "done") toast(`${count(done.removed, "file")} removed`, "ok");
    else toast(`${done.removed} of ${count(done.files, "file")} removed. ${done.failed.slice(0, 5).map((one) => `${one.path}: ${one.why}`).join(". ")}`, "error");
  } catch (failure) {
    failed(failure);
  }
  if (library === view.library && folder === view.folder) {
    view.chosen.clear();
    history.replaceState(null, "", addressOf(library, folder));
    drawDetails();
  }
  refresh();
}

function uploadMenu(at) {
  const choose = (folder) => {
    const input = el("input", { type: "file", multiple: true });
    if (folder) input.webkitdirectory = true;
    input.addEventListener("change", () =>
      startUpload([...input.files].map((file) => ({ file, path: file.webkitRelativePath || file.name }))));
    input.click();
  };
  menu(at, [{ text: "Files…", onclick: () => choose(false) }, { text: "Folder…", onclick: () => choose(true) }]);
}

async function startUpload(files) {
  const { library, folder } = view;
  if (files.length && (await upload(library, folder, files))) await refresh();
  drawDetails();
}

function acceptDrops(pane) {
  const takes = (event) => view.library && may(view.library, "write") && event.dataTransfer?.types.includes("Files");
  pane.addEventListener("dragover", (event) => {
    if (!takes(event)) return;
    event.preventDefault();
    event.dataTransfer.dropEffect = "copy";
    pane.classList.add("drop");
  });
  pane.addEventListener("dragleave", (event) => {
    if (!pane.contains(event.relatedTarget)) pane.classList.remove("drop");
  });
  pane.addEventListener("drop", async (event) => {
    pane.classList.remove("drop");
    if (!takes(event)) return;
    event.preventDefault();
    try {
      startUpload(await droppedFiles(event.dataTransfer));
    } catch (failure) {
      failed(failure);
    }
  });
}

// --- The details ---

let detailsAsked = 0;

async function drawDetails() {
  const { parts, library, folder } = view;
  const asked = (detailsAsked += 1);
  const chosen = entries().filter((entry) => view.chosen.has(entry.name));
  parts.side.classList.toggle("nothing", !chosen.length);
  if (!library || !chosen.length) {
    fill(parts.details, el("div.empty", {}, library ? "Choose a file to see its revisions" : "Open a library"));
    return;
  }
  if (chosen.length > 1) {
    const total = chosen.reduce((sum, entry) => sum + (entry.size || 0), 0);
    fill(parts.details, el("h2", {}, `${chosen.length} chosen`), el("div.facts", {}, size(total), " in the files chosen"));
    return;
  }
  const [entry] = chosen;
  const path = join(folder, entry.name);
  if (entry.folder) {
    fill(
      parts.details,
      el("h2", {}, entry.name),
      el("div.facts", {}, "Folder"),
      el("div.buttons", {}, button("Open", () => openEntry(entry)), button("Copy Path", () => copy(`usdcc://${library}/${path}`), { sign: "link" })),
    );
    return;
  }
  const revisions = el("div", {}, el("div.empty", {}, "Loading…"));
  fill(
    parts.details,
    el("h2", {}, entry.name),
    el("div.facts", {}, `${size(entry.size)}, ${when(entry.time)}`),
    el(
      "div.buttons",
      {},
      button("Download", () => download(library, path), { sign: "download" }),
      button("Copy Path", () => copy(`usdcc://${library}/${path}`), { sign: "link" }),
      may(library, "write") && button("Publish…", () => publish([path])),
    ),
    el("div.section", {}, "Revisions"),
    revisions,
  );
  try {
    const [found] = await Promise.all([api.history(library, path), state.labels.has(library) || readLabels(library)]);
    if (asked === detailsAsked) drawRevisions(revisions, library, found);
  } catch (failure) {
    if (asked === detailsAsked) fill(revisions, el("div.empty.bad", {}, failure.message));
  }
}

function drawRevisions(into, library, found) {
  if (!found.revisions.length) {
    fill(into, el("div.empty", {}, "Never published. A label goes on a revision, so publish it first."));
    return;
  }
  fill(into, found.revisions.map((one) => {
    const pinned = `${found.file}@${one.revision}`;
    const more = button("", (event) =>
      menu(event.currentTarget, [
        { text: "Download", onclick: () => download(library, pinned) },
        { text: `Copy Path @${one.revision}`, onclick: () => copy(`usdcc://${library}/${pinned}`) },
        ...one.labels
          .filter((label) => found.labels[label]?.[0] === one.revision)
          .map((label) => ({ text: `Copy Path @${label}`, onclick: () => copy(`usdcc://${library}/${found.file}@${label}`) })),
      ]), { look: "flat", sign: "more", title: `More for revision ${one.revision}` });
    const label = button("Label", (event) =>
      labelMenu(event.currentTarget, library, found, one.revision, changedLabels), { title: `Labels on revision ${one.revision}` });
    return el(
      "div.revision",
      {},
      el("span.number", {}, String(one.revision)),
      el(
        "div",
        {},
        el("div.who", {}, `${one.by}, ${when(one.time)}`),
        one.note && el("div.note", {}, one.note),
        one.labels.length > 0 && el("div.labels", {}, one.labels.map((name) => chip(kindOf(library, name), name))),
      ),
      el("div", {}, label, more),
    );
  }));
}
