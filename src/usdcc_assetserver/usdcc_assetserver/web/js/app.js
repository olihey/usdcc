// The asset server's page (docs/done/ASSET_SERVER_WEB.md): who is logged in, and which part is
// shown. The address after the # says which: #/<library>/<folder>?file=<name>, or #admin/<part>.

import { leaveAdmin, showAdmin } from "./admin.js";
import * as api from "./api.js";
import { placeOf, showBrowse } from "./browse.js";
import { button, el, fill } from "./dom.js";
import { showLogin } from "./login.js";
import { readInfo, runs, state } from "./state.js";
import { closeMenu } from "./ui.js";

const header = document.getElementById("header");
const main = document.getElementById("main");
const status = document.getElementById("status");

const say = (text) => (status.textContent = text);

function drawHeader() {
  const inAdmin = location.hash.startsWith("#admin");
  const link = (text, to, current) => {
    const made = el("a", { href: to }, text);
    if (current) made.className = "current";
    return made;
  };
  fill(
    header,
    el("img", { src: "icons/usdcc.png", alt: "" }),
    el("span.title", {}, "usdcc assets"),
    state.info && el("nav", {}, link("Libraries", "#/", !inAdmin), (state.info.admin || runs().length > 0) && link("Admin", "#admin", inAdmin)),
    el("span.grow"),
    state.info && el("span.status", { title: `Server ${state.info.version}` }, state.info.user),
    state.info && button("Log Out", () => logOut()),
  );
}

function logOut(why = "") {
  leaveAdmin();
  closeMenu();
  api.setToken("");
  state.info = null;
  state.labels.clear();
  for (const open of document.querySelectorAll("dialog, .toast")) open.remove();
  drawHeader();
  say("");
  showLogin(main, why, async () => {
    await readInfo();
    show();
  });
}

function show() {
  closeMenu();
  if (!state.info) return;
  if (location.hash.startsWith("#admin") && !state.info.admin && !runs().length) {
    // An address that was sent by somebody who may.
    history.replaceState(null, "", "#/");
  }
  drawHeader();
  if (location.hash.startsWith("#admin")) {
    showAdmin(main, location.hash.slice("#admin/".length), say);
    return;
  }
  leaveAdmin();
  showBrowse(main, placeOf(location.hash), say);
}

api.onLoggedOut((why) => state.info && logOut(why));
addEventListener("hashchange", show);

if (api.hasToken()) {
  drawHeader();
  try {
    await readInfo();
    show();
  } catch (failure) {
    logOut(failure.message);
  }
} else logOut();
