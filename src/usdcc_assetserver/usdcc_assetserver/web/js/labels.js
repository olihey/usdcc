// The Label menu of a revision, or of several files' newest ones, with the app's words
// (docs/done/REVISION_LABELS.md §4.2); and Publish.

import * as api from "./api.js";
import { count, el, nameOf } from "./dom.js";
import { kindOf, may, readLabels, state } from "./state.js";
import { ask, dialog, failed, field, menu, toast } from "./ui.js";

const list = (numbers) => numbers.join(", ");

// What putting or taking a label means for the paths pinned to it. `on` are the revisions of the
// file that have it, the newest first.
function putting(kind, revision, on) {
  const { name } = kind;
  if (kind.unique && on.length) {
    return `${name} moves from revision ${list(on)} to ${revision}. Paths pinned to @${name} read ${revision} from now on.`;
  }
  const newest = Math.max(revision, ...on);
  const read = newest === revision ? `read ${revision} from now on` : `still read ${newest}`;
  return `${name} goes on revision ${revision}${on.length ? " too" : ""}. Paths pinned to @${name} ${read}.`;
}

function taking(name, revision, on) {
  const left = on.filter((number) => number !== revision);
  const read = left.length ? `will read revision ${Math.max(...left)} instead` : "will stop reading";
  return `${name} comes off revision ${revision}. Paths pinned to @${name} ${read}.`;
}

// The labels to offer: the library's in their order, a retired one only where it's on, and any
// that's on but was never on the list.
function offered(library, isOn) {
  const kinds = state.labels.get(library)?.labels || [];
  return kinds.filter((kind) => !kind.retired || isOn(kind.name));
}

// The menu for one revision. `history` is the file's; `changed` is called after a change.
export async function labelMenu(at, library, history, revision, changed) {
  try {
    if (!state.labels.has(library)) await readLabels(library);
  } catch (failure) {
    failed(failure);
    return;
  }
  const on = (name) => history.labels[name] || [];
  const has = (name) => on(name).includes(revision);
  const kinds = offered(library, has);
  const unlisted = Object.keys(history.labels).filter((name) => has(name) && !kindOf(library, name));
  const items = [...kinds, ...unlisted.map((name) => ({ name, needs: "labels", retired: true }))].map((kind) => {
    const allowed = may(library, kind.needs);
    return {
      text: kind.name + (kind.retired ? " (retired)" : ""),
      checked: has(kind.name),
      dot: kind.color || "",
      title: allowed ? kind.description : `That needs the right '${kind.needs}'`,
      disabled: !allowed,
      onclick: async () => {
        const off = has(kind.name);
        const said = off ? taking(kind.name, revision, on(kind.name)) : putting(kind, revision, on(kind.name));
        if (!(await ask(nameOf(history.file), said, off ? "Take Off" : "Put On", off ? "danger" : "primary"))) return;
        try {
          if (off) await api.removeLabel(library, kind.name, history.file, revision);
          else await api.putLabel(library, kind.name, history.file, revision);
        } catch (failure) {
          failed(failure);
        }
        changed();
      },
    };
  });
  if (items.some((item) => item.disabled)) items.push(null, "Those greyed out need a right you don't have in this library.");
  menu(at, items.length ? items : ["This library has no labels."]);
}

// The menu for the newest revision of each of `files`.
export async function labelMenuForMany(at, library, files, changed) {
  let histories;
  try {
    if (!state.labels.has(library)) await readLabels(library);
    histories = await atMost(8, files, (file) => api.history(library, file));
  } catch (failure) {
    failed(failure);
    return;
  }
  const never = histories.filter((history) => !history.revisions.length);
  if (never.length) {
    const named = nameOf(never[0].file) + (never.length > 1 ? ` and ${never.length - 1} more` : "");
    menu(at, [`${named}: nothing is published. A label goes on a revision.`]);
    return;
  }
  const newest = (history) => history.revisions[0].revision;
  const has = (history, name) => (history.labels[name] || []).includes(newest(history));
  const items = offered(library, (name) => histories.some((history) => has(history, name))).map((kind) => {
    const { name } = kind;
    const all = histories.every((history) => has(history, name));
    // A retired one comes off those that have it, and is never put on.
    const off = all || kind.retired;
    const allowed = may(library, kind.needs);
    return {
      text: name + (kind.retired ? " (retired)" : ""),
      checked: all,
      dot: kind.color || "",
      title: allowed ? kind.description : `That needs the right '${kind.needs}'`,
      disabled: !allowed,
      onclick: async () => {
        const wanted = histories.filter((history) => has(history, name) === off);
        const moving = kind.unique && !off ? wanted.filter((history) => history.labels[name]?.length).length : 0;
        const said = off
          ? `${name} comes off the newest revision of ${count(wanted.length, "file")}. Paths pinned to @${name} read an older revision that has it, or stop reading.`
          : `${name} goes on the newest revision of ${count(wanted.length, "file")}.` +
            (moving ? ` On ${moving} of them it moves from another revision.` : "") +
            ` Paths pinned to @${name} read those from now on.`;
        if (!(await ask(`Label ${count(files.length, "File")}`, said, off ? "Take Off" : "Put On", off ? "danger" : "primary"))) return;
        const refused = [];
        await atMost(4, wanted, async (history) => {
          try {
            if (off) await api.removeLabel(library, name, history.file, newest(history));
            else await api.putLabel(library, name, history.file, newest(history));
          } catch (failure) {
            refused.push(`${nameOf(history.file)}: ${failure.message}`);
          }
        });
        const done = wanted.length - refused.length;
        toast(
          [`${name} is ${off ? "off" : "on"} ${done} of ${count(wanted.length, "file")}`, ...refused.slice(0, 5)].join(". "),
          refused.length ? "error" : "ok",
        );
        changed();
      },
    };
  });
  menu(at, items.length ? items : ["This library has no labels."]);
}

// Asks for a note and publishes. Answers whether anything was asked of the server.
export async function publishFiles(library, files) {
  const note = el("textarea", { rows: 3, maxLength: 2000, placeholder: "What changed, for the history" });
  const one = files.length === 1;
  const done = await dialog(
    one ? `Publish ${nameOf(files[0])}` : `Publish ${count(files.length, "File")}`,
    [
      el("p", {}, one ? "The file as it is becomes its next revision." : "Each file as it is becomes its next revision."),
      field("Note", note),
    ],
    { accept: "Publish", onaccept: () => api.publish(library, files, note.value) },
  );
  if (!done) return false;
  sayPublished(done);
  return true;
}

export function sayPublished({ published, unchanged, refused }) {
  const said = [];
  if (published.length === 1) said.push(`${nameOf(published[0].file)} is revision ${published[0].revision}`);
  else if (published.length) said.push(`${count(published.length, "file")} published`);
  if (unchanged.length === 1) said.push(`${nameOf(unchanged[0])} is the same as its last revision`);
  else if (unchanged.length) said.push(`${count(unchanged.length, "file")} are the same as their last revisions`);
  if (said.length) toast(said.join(", "), published.length ? "ok" : "info");
  for (const [folder, names, why] of refused) toast(`Not published, ${count(names.length, "file")} of ${folder || "the library"}: ${why}`, "error");
}

// Calls `work` for each of `all`, some at once. Answers the results in their order.
export async function atMost(some, all, work) {
  const results = [];
  let next = 0;
  const one = async () => {
    while (next < all.length) {
      const at = next;
      next += 1;
      results[at] = await work(all[at], at);
    }
  };
  await Promise.all(Array.from({ length: Math.min(some, all.length) }, one));
  return results;
}
