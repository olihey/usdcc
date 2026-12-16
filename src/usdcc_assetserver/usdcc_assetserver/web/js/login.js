// The login: a token, typed once for the tab.

import * as api from "./api.js";
import { el, fill } from "./dom.js";

// `why` says what happened to the login there was. `done` is called once the server took one.
export function showLogin(main, why, done) {
  const token = el("input", { type: "password", autocomplete: "off", placeholder: "uas_…", "aria-label": "Token", spellcheck: false });
  const said = el("div.bad", { role: "alert" }, why || "");
  const enter = el("button.primary", { type: "submit" }, "Log In");
  const form = el(
    "form",
    {},
    el("img", { src: "icons/usdcc.png", alt: "" }),
    el("h1", {}, "usdcc assets"),
    el("div.muted", {}, location.host),
    token,
    enter,
    said,
    el("div.label", {}, "The token you were given for this server, the one usdcc has too. It's kept until this tab is closed."),
  );
  form.addEventListener("submit", async (event) => {
    event.preventDefault();
    const typed = token.value.trim();
    // A header takes nothing else, and no token has anything else.
    if (!/^[\x21-\x7e]+$/.test(typed)) {
      said.textContent = typed ? "That isn't a token" : "Paste your token";
      return;
    }
    enter.disabled = true;
    said.textContent = "";
    api.setToken(typed);
    try {
      await done();
    } catch (failure) {
      api.setToken("");
      said.textContent = failure.message;
      token.select();
    } finally {
      enter.disabled = false;
    }
  });
  fill(main, el("div.login", {}, form));
  token.focus();
}
