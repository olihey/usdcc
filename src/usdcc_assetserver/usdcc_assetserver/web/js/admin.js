// Administration: the server's users and libraries for who runs it, and the labels of a library for
// who runs that one (docs/done/ASSET_SERVER_WEB.md §3.6).

import * as api from "./api.js";
import { button, count, el, fill, when } from "./dom.js";
import { readInfo, readLabels, runs, state } from "./state.js";
import { ask, copy, dialog, dot, failed, field, menu, tabs, toast } from "./ui.js";

const EVERY = "*";
const SHOWN = ["read", "write", "labels", "admin"];
const MEANS = {
  read: "List and read files",
  write: "Upload, remove, move and publish",
  labels: "Put labels on revisions",
  admin: "All of it, and the library's list of labels",
};

let timer = 0;
let drawn = 0;

export function leaveAdmin() {
  clearTimeout(timer);
  drawn += 1;
}

export async function showAdmin(main, what, say) {
  leaveAdmin();
  const page = drawn;
  const server = state.info.admin;
  const current = server && what !== "libraries" ? "Users" : "Libraries";
  const tools = el("div.toolbar");
  const body = el("div.scroll", {}, el("div.empty", {}, "Loading…"));
  const items = [["Libraries", "#admin/libraries"]];
  if (server) items.unshift(["Users", "#admin/users"]);
  fill(main, el("div.admin", {}, tabs(items, current), tools, body));
  const here = () => page === drawn;
  const draw = async () => {
    try {
      if (current === "Users") await drawUsers(tools, body, say, here, draw);
      else await drawLibraries(tools, body, say, here, draw);
    } catch (failure) {
      if (here()) fill(body, el("div.empty.bad", {}, failure.message));
    }
  };
  await draw();
}

// Does something and draws the page again. What's refused is said in a toast.
async function act(call, draw, said = "") {
  try {
    await call();
    if (said) toast(said, "ok");
  } catch (failure) {
    failed(failure);
  }
  await draw();
}

// --- Users ---

const rightsText = (libraries) =>
  Object.entries(libraries)
    .filter(([, rights]) => rights.length)
    .map(([library, rights]) => `${library === EVERY ? "every library" : library}: ${rights.join(", ")}`)
    .join("; ") || "nothing yet";

async function libraryNames(users) {
  const names = new Set([...state.info.libraries.map((one) => one.name)]);
  // A library that was taken off keeps its rights: they're shown, so they can be taken away.
  for (const user of users) for (const name of Object.keys(user.libraries)) if (name !== EVERY) names.add(name);
  return [...names].sort();
}

async function drawUsers(tools, body, say, here, draw) {
  const { users } = await api.users();
  if (!here()) return;
  const names = await libraryNames(users);
  fill(tools, button("Add User…", () => addUser(names, draw), { sign: "plus" }));
  const rows = users.map((user) => {
    const { name } = user;
    const tokens = button(count(user.tokens.length, "token"), () => showTokens(user, draw), { title: "The user's tokens" });
    return el(
      "tr",
      {},
      el("td", {}, name, name === state.info.user && el("span.muted", {}, " (you)")),
      el("td.wrap.name", { title: rightsText(user.libraries) }, rightsText(user.libraries)),
      el("td", {}, tokens),
      el("td", {}, button("Rights…", () => editRights(user, names, draw)), " ", button("", () => removeUser(user, draw), { look: "danger", sign: "trash", title: `Remove ${name}` })),
    );
  });
  fill(body, el("table.list", {}, el("thead", {}, el("tr", {}, ["User", "May", "Tokens", ""].map((head) => el("th", {}, head)))), el("tbody", {}, rows)));
  say(count(users.length, "user"));
}

// The table of rights, a row for a library. `read()` answers what's checked, with the rights the
// table doesn't show as they were.
function rightsTable(names, libraries) {
  const boxes = new Map();
  const row = (library, text) => {
    const held = libraries[library] || [];
    const mine = new Map(SHOWN.map((right) => [right, el("input", { type: "checkbox", checked: held.includes(right), "aria-label": `${text}: ${right}` })]));
    const admin = mine.get("admin");
    const follow = () => {
      for (const [right, box] of mine) if (right !== "admin") box.disabled = admin.checked;
    };
    admin.addEventListener("change", follow);
    // Whoever may do something to files needs to see them.
    for (const right of ["write", "labels"]) mine.get(right).addEventListener("change", ({ target }) => target.checked && (mine.get("read").checked = true));
    follow();
    boxes.set(library, mine);
    return el("tr", {}, el("td", {}, text), SHOWN.map((right) => el("td", {}, mine.get(right))));
  };
  const table = el(
    "table.list.rights",
    {},
    el("thead", {}, el("tr", {}, el("th", {}, "Library"), SHOWN.map((right) => el("th", { title: MEANS[right] }, right)))),
    el("tbody", {}, row(EVERY, "Every library"), names.map((name) => row(name, name))),
  );
  const read = () => {
    const found = {};
    for (const [library, mine] of boxes) {
      const other = (libraries[library] || []).filter((right) => !SHOWN.includes(right));
      const held = [...SHOWN.filter((right) => mine.get(right).checked), ...other];
      if (held.length) found[library] = held;
    }
    return found;
  };
  return { table: el("div.boxed", {}, table), read };
}

const RUNS = "admin in every library is running this server: its users and its libraries.";

async function addUser(names, draw) {
  const name = el("input", { type: "text", maxLength: 64, autocomplete: "off", placeholder: "anna" });
  const note = el("input", { type: "text", maxLength: 200, placeholder: "What the token is for: laptop" });
  const rights = rightsTable(names, {});
  const made = await dialog("Add User", [field("Name", name), field("Note", note), rights.table, el("p.muted", {}, RUNS)], {
    accept: "Add",
    onaccept: () => api.addUser(name.value.trim(), rights.read(), note.value),
  });
  if (!made) return;
  await showToken(made);
  await draw();
}

function showToken({ user, token }) {
  const shown = el("input.mono", { value: token, readOnly: true, "aria-label": "Token" });
  shown.addEventListener("focus", () => shown.select());
  return dialog(`Token for ${user}`, [
    el("p", {}, "It's shown this once: the server keeps only its hash. Whoever has it can do what the user may."),
    el("div.token-row", {}, shown, button("Copy", () => copy(token))),
  ], { cancel: "Close" });
}

async function editRights(user, names, draw) {
  const rights = rightsTable(names, user.libraries);
  const done = await dialog(`What ${user.name} May Do`, [rights.table, el("p.muted", {}, RUNS)], {
    accept: "Save",
    onaccept: async () => {
      await api.setRights(user.name, rights.read());
      return true;
    },
  });
  if (!done) return;
  if (user.name === state.info.user) await readInfo().catch(failed);
  await draw();
}

async function showTokens(user, draw) {
  const result = await dialog(`Tokens of ${user.name}`, el("div.boxed", {}, el("table.list", {}, el("tbody", {}, user.tokens.length
    ? user.tokens.map((token) =>
      el("tr", {}, el("td.name", {}, token.note || el("span.muted", {}, "no note")), el("td", {}, when(token.made)), el("td.mono", {}, token.id),
        el("td", {}, button("Take Back", (event) => event.currentTarget.dispatchEvent(new CustomEvent("take", { bubbles: true, detail: token })), { look: "danger" }))))
    : el("tr", {}, el("td.empty", {}, "None: this user can't log in"))))), {
    accept: "New Token…",
    cancel: "Close",
    broad: true,
    onaccept: () => "new",
    ready: ({ shown, finish }) => shown.addEventListener("take", ({ detail }) => finish(detail)),
  });
  if (!result) return;
  if (result === "new") {
    const note = el("input", { type: "text", maxLength: 200, placeholder: "farm" });
    const made = await dialog(`New Token for ${user.name}`, field("For", note), { accept: "Make", onaccept: () => api.addToken(user.name, note.value) });
    if (made) await showToken(made);
  } else {
    const named = result.note ? `'${result.note}'` : result.id;
    if (await ask("Take Back Token", `Whatever uses the token ${named} of ${user.name} can't log in any more.`, "Take Back", "danger")) {
      await act(() => api.removeToken(user.name, result.id), draw, "The token is taken back");
      return;
    }
  }
  await draw();
}

async function removeUser(user, draw) {
  const lines = [`${user.name} and ${count(user.tokens.length, "token")} will be gone. What they saved and published stays.`];
  if (user.name === state.info.user) lines.unshift("That's you: you'll be logged out.");
  if (await ask("Remove User", lines, "Remove", "danger")) await act(() => api.removeUser(user.name), draw, `${user.name} is removed`);
}

// --- Libraries ---

const yes = (value, good, bad) => (value === null ? el("span.muted", {}, "?") : value ? good : el("span.warn", {}, bad));

async function drawLibraries(tools, body, say, here, draw) {
  clearTimeout(timer);
  if (!state.info.admin) {
    // Who runs a library and not the server: its labels, and a scan.
    const rows = runs().map(({ name }) =>
      el("tr", {}, el("td.name", {}, name), el("td", {}, button("Labels…", () => editLabels(name)), " ", button("Scan Now", () => act(() => api.scan(name), draw, `${name} is being scanned`)))));
    fill(tools);
    tools.classList.add("hidden");
    fill(body, el("table.list", {}, el("tbody", {}, rows)));
    say(count(rows.length, "library", "libraries"));
    return;
  }
  const { libraries } = await api.libraries();
  if (!here()) return;
  fill(
    tools,
    button("New Library…", () => addLibrary(false, draw), { sign: "plus" }),
    button("Add Existing…", () => addLibrary(true, draw)),
    el("span.grow"),
    button("", draw, { look: "flat", sign: "reload", title: "Reload" }),
  );
  const rows = libraries.map((one) => {
    const { name } = one;
    const served = one.state === "served";
    const more = button("", (event) => menu(event.currentTarget, [
      { text: "Scan Now", disabled: !served || one.scanning, onclick: () => act(() => api.scan(name), draw) },
      { text: "Allow Uploads From This Page", disabled: !served || one.uploads === true, onclick: () => act(() => api.allowUploads(name), draw, `Files can be uploaded to ${name} from ${api.ORIGIN}`) },
      null,
      { text: "Take Off This Server…", disabled: one.fixed, title: one.fixed ? "It's on the server's command line, and taken off there" : "", onclick: () => takeOff(name, draw) },
    ]), { look: "flat", sign: "more", title: `More for ${name}` });
    return el(
      "tr",
      {},
      el("td.name", {}, name, !served && el("span.bad", {}, " its bucket isn't there, or can't be used")),
      el("td.num", {}, one.files.toLocaleString()),
      el("td", {}, one.scanning ? "Scanning…" : one.scanned ? when(one.scanned) : "never"),
      el("td", { title: "Whether the store tells the server what changed. Without that, only a scan sees it" }, yes(one.reports, "reported", "by scans only")),
      el("td", { title: `Whether files can be uploaded from ${api.ORIGIN}` }, yes(one.uploads, "allowed", "not allowed")),
      el("td", {}, button("Labels…", () => editLabels(name), { disabled: !served }), " ", more),
    );
  });
  const heads = ["Library", "Files", "Last scan", "Changes", "Uploads here", ""];
  fill(body, el("table.list", {}, el("thead", {}, el("tr", {}, heads.map((head, at) => el(at === 1 ? "th.num" : "th", {}, head)))), el("tbody", {}, rows)),
    rows.length ? null : el("div.empty", {}, "No library yet"));
  say(count(rows.length, "library", "libraries"));
  if (libraries.some((one) => one.scanning)) timer = setTimeout(() => here() && draw(), 2000);
}

async function addLibrary(existing, draw) {
  const name = el("input", { type: "text", maxLength: 63, autocomplete: "off", placeholder: "matlib" });
  const said = existing
    ? "A bucket of the store's that's there already. From then on the store keeps every version of its files, tells this server of changes unless it tells another, and takes uploads from this page. The files stay as they are."
    : "The store gets a new bucket of this name: 3 to 63 lowercase letters, digits and -.";
  const made = await dialog(existing ? "Add Existing Library" : "New Library", [field("Name", name), el("p.muted", {}, said)], {
    accept: existing ? "Add" : "Make",
    onaccept: () => api.addLibrary(name.value.trim(), existing),
  });
  if (!made) return;
  toast(`${made.name} is served. Users need rights in it, unless they have them in every library`, "ok");
  if (made.uploads === false) toast(`The store doesn't take uploads to ${made.name} from this page. The server's guide says how to allow them there`, "warning");
  await readInfo().catch(failed);
  await draw();
}

async function takeOff(name, draw) {
  const lines = [
    `${name} won't be served any more, and paths into it stop reading.`,
    "Its bucket stays in the store with every file and version. What users may do in it is kept, and applies again if it's added again.",
  ];
  if (!(await ask("Take Off This Server", lines, "Take Off", "danger"))) return;
  await act(() => api.takeOff(name), async () => {
    await readInfo().catch(failed);
    await draw();
  }, `${name} is off this server`);
}

// --- A library's labels, as Manage Labels... in the app (docs/done/REVISION_LABELS.md §4.5) ---

const NEEDS = [["write", "Anyone who may write"], ["labels", "The right 'labels'"], ["admin", "Admins only"]];
const COLORS = ["", "green", "amber", "red", "blue", "grey"];

async function editLabels(library) {
  let found;
  try {
    found = await readLabels(library);
  } catch (failure) {
    failed(failure);
    return;
  }
  const kinds = found.labels.map((kind) => ({ ...kind }));
  let at = 0;
  const rows = el("tbody");
  const form = el("div", {});
  const adding = el("input", { type: "text", maxLength: 64, placeholder: "a new label", "aria-label": "A new label's name" });
  const error = el("div.error");

  const add = () => {
    const name = adding.value.trim();
    error.textContent = !/^[a-z][a-z0-9_-]{0,63}$/.test(name) || ["newest", "latest"].includes(name)
      ? `'${name}' can't be a label: a lowercase letter, then lowercase letters, digits, - and _; not 'newest' or 'latest'.`
      : kinds.some((kind) => kind.name === name) ? `The list has '${name}' already.` : "";
    if (error.textContent) return;
    kinds.push({ name, description: "", unique: false, needs: "labels", color: "", retired: false });
    at = kinds.length - 1;
    adding.value = "";
    draw();
  };
  adding.addEventListener("keydown", (event) => {
    if (event.key !== "Enter") return;
    // Enter here adds the label, and doesn't save the list.
    event.preventDefault();
    add();
  });
  const move = (by) => {
    const to = at + by;
    if (to < 0 || to >= kinds.length) return;
    [kinds[at], kinds[to]] = [kinds[to], kinds[at]];
    at = to;
    draw();
  };

  const drawRows = () =>
    fill(rows, kinds.map((kind, place) => {
      const row = el("tr.selectable", { onclick: () => ((at = place), draw()) },
        el("td", {}, dot(kind.color), " ", kind.name),
        el("td", {}, kind.retired ? "retired" : kind.unique ? "one revision" : "any revisions"),
        el("td", {}, kind.needs),
        el("td.name", {}, kind.description));
      if (place === at) row.classList.add("selected");
      return row;
    }));

  function draw() {
    drawRows();
    const kind = kinds[at];
    if (!kind) {
      fill(form);
      return;
    }
    const change = (key, value) => {
      kind[key] = value;
      drawRows();
    };
    const description = el("input", { type: "text", maxLength: 200, value: kind.description, placeholder: "What it means, for its tooltip" });
    description.addEventListener("input", () => change("description", description.value));
    const choice = (key, options) => {
      const made = el("select", {}, options.map(([value, text]) => el("option", { value }, text)));
      made.value = kind[key];
      made.addEventListener("change", () => change(key, made.value));
      return made;
    };
    const check = (key, text) => {
      const made = el("input", { type: "checkbox", checked: kind[key] });
      made.addEventListener("change", () => change(key, made.checked));
      return el("label.check", {}, made, text);
    };
    fill(
      form,
      field("Description", description),
      field("Put on by", choice("needs", NEEDS)),
      field("Color", choice("color", COLORS.map((color) => [color, color || "none"]))),
      check("unique", "On one revision of a file at a time: put on another, it moves"),
      check("retired", "Retired: read where it is and taken off, but not put on any more"),
    );
  }
  form.className = "label-form";
  draw();
  const tools = el(
    "div.token-row",
    {},
    adding,
    button("Add", add),
    button("Remove", () => {
      kinds.splice(at, 1);
      at = Math.max(0, at - 1);
      draw();
    }, { title: "Takes it out of the list. One that's on a revision can't go: retire it instead." }),
    button("Move Up", () => move(-1)),
    button("Move Down", () => move(1)),
  );
  const heads = ["Label", "On", "Needs", "Description"];
  const saved = await dialog(
    `Labels of ${library}`,
    [el("div.boxed", {}, el("table.list", {}, el("thead", {}, el("tr", {}, heads.map((head) => el("th", {}, head)))), rows)), tools, error, form],
    { accept: "Save", broad: true, onaccept: () => api.setLabels(library, kinds, found.etag) },
  );
  if (!saved) return;
  state.labels.set(library, saved);
  toast(`The labels of ${library} are saved`, "ok");
}
