// Uploads: the files are listed with what each would do, then hashed, asked for and sent to the
// store, a few at a time (docs/done/ASSET_SERVER_WEB.md §3.4).

import * as api from "./api.js";
import { button, count, el, fill, join, size } from "./dom.js";
import { sayPublished } from "./labels.js";
import * as recent from "./recent.js";
import { state } from "./state.js";
import { dialog, field } from "./ui.js";

const AT_ONCE = 4;
// The most S3 takes in one upload, as the server has it.
const MOST = 5 * 1024 ** 3;

// --- What was dropped ---

// The files of a drop as [{file, path}], with the folders they were in. Read at once: the browser
// takes a drop's entries away when the event is over.
export async function droppedFiles(transfer) {
  const roots = [...transfer.items].filter((item) => item.kind === "file").map((item) => item.webkitGetAsEntry?.() || item.getAsFile());
  const found = [];
  const walk = async (entry, above) => {
    if (entry instanceof File) found.push({ file: entry, path: entry.name });
    else if (entry.isFile) {
      found.push({ file: await new Promise((resolve, reject) => entry.file(resolve, reject)), path: join(above, entry.name) });
    } else {
      const reader = entry.createReader();
      // A folder is read some entries at a time, until there are none.
      for (;;) {
        const some = await new Promise((resolve, reject) => reader.readEntries(resolve, reject));
        if (!some.length) break;
        for (const one of some) await walk(one, join(above, entry.name));
      }
    }
  };
  for (const root of roots) if (root) await walk(root, "");
  return found;
}

// --- One file ---

class Stopped extends Error {}

// Hashes on the worker. `progress` is given the bytes done.
function hash(worker, file, progress, signal) {
  return new Promise((resolve, reject) => {
    worker.onmessage = ({ data }) => {
      if (data.sha256) resolve(data.sha256);
      else if (data.error) reject(new Error(data.error));
      else progress(data.done);
    };
    worker.onerror = () => reject(new Error("The file couldn't be hashed"));
    signal.addEventListener("abort", () => reject(new Stopped()), { once: true });
    worker.postMessage({ file });
  });
}

// Sends the bytes to the store. Answers its status and the ETag. XMLHttpRequest, as fetch() doesn't
// say how far an upload is.
function send(url, headers, file, progress, signal) {
  return new Promise((resolve, reject) => {
    const request = new XMLHttpRequest();
    request.open("PUT", url);
    for (const [name, value] of Object.entries(headers)) request.setRequestHeader(name, value);
    request.upload.onprogress = (event) => progress(event.loaded);
    request.onload = () => resolve({ status: request.status, etag: request.getResponseHeader("ETag") || "" });
    request.onerror = () =>
      reject(new Error(`The store at ${new URL(url).origin} didn't take it: it isn't reachable from here, or doesn't let this page (${api.ORIGIN}) upload. Admin > Libraries can allow that`));
    request.onabort = () => reject(new Stopped());
    if (signal.aborted) return reject(new Stopped());
    signal.addEventListener("abort", () => request.abort(), { once: true });
    request.send(file);
  });
}

// --- The dialog ---

const SAID = {
  new: "New",
  replaces: "Replaces",
  same: "Unchanged",
  waiting: "Waiting",
  done: "Uploaded",
  changed: "Changed meanwhile",
  failed: "Failed",
  stopped: "Stopped",
};

// Why the server would refuse the file before it's asked; empty when it wouldn't.
function whyNot(path, file) {
  if (path.split("/").some((name) => name.startsWith("."))) return "Skipped: its name, or its folder's, begins with a dot";
  if (file.size > MOST) return "Larger than 5 GB, the most in one upload";
  return "";
}

// What's at each path now, by path: its ETag and hash.
async function whatIsThere(library, paths) {
  const there = new Map();
  const most = state.info.folder_limit;
  for (let at = 0; at < paths.length; at += most) {
    for (const file of (await api.urls(library, paths.slice(at, at + most))).files) there.set(file.path, file);
  }
  for (const path of paths) {
    const known = recent.entryOf(library, path);
    if (known?.entry && (!there.has(path) || known.was.includes(there.get(path).etag))) there.set(path, known.entry);
    else if (recent.isGone(library, path)) there.delete(path);
  }
  return there;
}

// Asks, uploads and publishes. Answers whether something was sent.
export async function upload(library, folder, dropped) {
  const jobs = [];
  const skipped = [];
  for (const { file, path } of dropped) {
    const why = whyNot(path, file);
    if (why) skipped.push({ path, why });
    else jobs.push({ file, path: join(folder, path), shown: path, state: "new", done: 0 });
  }
  jobs.sort((a, b) => (a.path < b.path ? -1 : 1));

  const rows = el("tbody");
  const summary = el("p");
  const bar = el("span");
  const progress = el("div.progress.hidden", {}, bar);
  const publish = el("input", { type: "checkbox", checked: true });
  const note = el("input", { type: "text", maxLength: 2000, placeholder: "What changed, for the history" });
  const options = el("div", {}, el("label.check", {}, publish, "Publish as a revision, so it can have a label"), field("Note", note));
  publish.addEventListener("change", () => (note.disabled = !publish.checked));

  for (const job of jobs) {
    job.cell = el("td", {});
    rows.append(el("tr", {}, el("td.name", { title: job.path }, job.shown), el("td.num", {}, size(job.file.size)), job.cell));
  }
  for (const { path, why } of skipped) {
    rows.append(el("tr", {}, el("td.name", { title: path }, path), el("td"), el("td.said.warn", {}, why)));
  }

  const say = (job, how, why = "") => {
    job.state = how;
    job.why = why;
    fill(job.cell, why ? `${SAID[how]}: ${why}` : SAID[how]);
    job.cell.title = why;
    job.cell.className = `said ${{ failed: "bad", changed: "warn", replaces: "warn", done: "state-done" }[how] || ""}`;
  };

  const stop = new AbortController();
  const leaving = (event) => event.preventDefault();
  let sent = false;
  let working = false;
  let begin = () => {};
  let there = new Map();

  const drawProgress = () => {
    const total = jobs.reduce((sum, job) => sum + job.file.size + 1, 0);
    const done = jobs.reduce((sum, job) => sum + (["done", "same"].includes(job.state) ? job.file.size + 1 : job.done), 0);
    bar.style.width = `${(100 * done) / total}%`;
  };

  async function one(job, worker, signal) {
    const { file, path } = job;
    try {
      // Hashing and sending are each half of what's shown.
      say(job, "waiting");
      fill(job.cell, "Reading…");
      const sha256 = await hash(worker, file, (bytes) => ((job.done = bytes / 2), drawProgress()), signal);
      const was = there.get(path);
      if (job.state === "stopped" || signal.aborted) throw new Stopped();
      const base = job.over ? "any" : was ? was.etag : "none";
      // Asked for one by one: a URL is good for minutes, and a queue may be long.
      const { files: [answer] } = await api.uploads(library, [{ path, size: file.size, sha256, base }]);
      if (answer.exists) {
        say(job, "same");
        return;
      }
      fill(job.cell, "Sending…");
      const { status, etag } = await send(answer.url, answer.headers, file, (bytes) => ((job.done = (file.size + bytes) / 2), drawProgress()), signal);
      if (status === 412 || (status === 404 && was)) say(job, "changed", "somebody saved it since it was listed");
      else if (status === 400) say(job, "failed", "the file changed while it was read");
      else if (status === 403) say(job, "failed", "the store refused it. Try again");
      else if (status !== 200) say(job, "failed", `the store answered ${status}`);
      else {
        sent = true;
        recent.wrote(library, path, { size: file.size, time: new Date().toISOString(), etag, sha256 }, was?.etag);
        there.set(path, { etag, sha256 });
        say(job, "done");
      }
    } catch (failure) {
      if (failure instanceof Stopped) say(job, "stopped");
      else say(job, "failed", failure.message);
    } finally {
      drawProgress();
    }
  }

  async function run(waiting) {
    waiting.forEach((job) => {
      job.done = 0;
      say(job, "waiting");
    });
    let next = 0;
    const slot = async () => {
      const worker = new Worker(new URL("hash_worker.js", import.meta.url), { type: "module" });
      try {
        while (next < waiting.length && !stop.signal.aborted) await one(waiting[next++], worker, stop.signal);
      } finally {
        worker.terminate();
      }
    };
    await Promise.all(Array.from({ length: Math.min(AT_ONCE, waiting.length) }, slot));
    for (const job of waiting) if (job.state === "waiting") say(job, "stopped");
  }

  const body = [
    summary,
    el("div.boxed", {}, el("table.list", {}, el("thead", {}, el("tr", {}, el("th", {}, "File"), el("th.num", {}, "Size"), el("th", {}, ""))), rows)),
    progress,
    options,
  ];

  await dialog(`Upload to ${folder ? join(library, folder) : library}`, body, {
    accept: "Upload",
    broad: true,
    ready: async ({ foot, agree, refuse, finish }) => {
      agree.disabled = true;
      summary.textContent = "Looking at what's there…";
      try {
        there = await whatIsThere(library, jobs.map((job) => job.path));
      } catch (failure) {
        summary.textContent = failure.message;
        summary.className = "bad";
        return;
      }
      for (const job of jobs) say(job, there.has(job.path) ? "replaces" : "new");
      const replaced = jobs.filter((job) => job.state === "replaces").length;
      summary.textContent = `${count(jobs.length, "file")}, ${size(jobs.reduce((sum, job) => sum + job.file.size, 0))}.` +
        (replaced ? ` ${replaced} of them ${replaced === 1 ? "is" : "are"} there already and will be replaced. The store keeps what was.` : "");
      agree.disabled = !jobs.length;

      const start = async (waiting) => {
        const published = publish.checked;
        options.classList.add("hidden");
        progress.classList.remove("hidden");
        agree.classList.add("hidden");
        for (const extra of foot.querySelectorAll(".extra")) extra.remove();
        addEventListener("beforeunload", leaving);
        summary.textContent = "Uploading…";
        refuse.textContent = "Stop";
        working = true;
        await run(waiting);
        const ready = jobs.filter((job) => (job.state === "done" || job.state === "same") && !job.published);
        if (published && ready.length) {
          summary.textContent = "Publishing…";
          refuse.disabled = true;
          const done = await api.publish(library, ready.map((job) => job.path), note.value);
          const made = new Set([...done.published.map((each) => each.file), ...done.unchanged]);
          for (const job of ready) if (made.has(job.path)) job.published = true;
          sayPublished(done);
          sent = true;
          refuse.disabled = false;
        }
        working = false;
        removeEventListener("beforeunload", leaving);
        refuse.textContent = "Close";
        const of = (...how) => jobs.filter((job) => how.includes(job.state));
        const uploaded = of("done").length;
        const same = of("same").length;
        const again = of("failed", "stopped");
        const changed = of("changed");
        if (uploaded + same === jobs.length && !skipped.length) {
          finish(true);
          return;
        }
        summary.textContent = `${uploaded} of ${count(jobs.length, "file")} uploaded${same ? `, ${same} unchanged` : ""}.`;
        if (stop.signal.aborted) return;
        const extra = (made) => {
          made.classList.add("extra");
          foot.insertBefore(made, agree);
        };
        if (again.length) extra(button(`Retry ${again.length}`, () => start(again)));
        if (changed.length) {
          extra(button(`Replace ${changed.length} Anyway`, () => {
            for (const job of changed) job.over = true;
            start(changed);
          }, { look: "danger" }));
        }
      };
      begin = () => start(jobs);
      // While files are sent, the button that closes stops them, and shows what got there.
      refuse.addEventListener("click", (event) => {
        if (!working) return;
        stop.abort();
        event.stopImmediatePropagation();
      }, { capture: true });
    },
    onaccept: () => {
      begin();
      return undefined;
    },
  });
  return sent;
}
