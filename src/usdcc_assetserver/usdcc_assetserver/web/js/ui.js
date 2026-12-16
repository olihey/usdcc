// Dialogs, menus and toasts, as the app has them.

import { button, el, icon } from "./dom.js";

// --- Toasts ---

export function toast(text, kind = "info") {
  const shown = el(`div.toast.${kind}`, {}, el("span", {}, text));
  shown.append(button("", () => shown.remove(), { look: "flat", sign: "close", title: "Close" }));
  document.getElementById("toasts").append(shown);
  // An error stays until it's closed: it's the only place that says why.
  if (kind !== "error") setTimeout(() => shown.remove(), 6000);
}

export const failed = (failure) => toast(failure.message || String(failure), "error");

// --- Dialogs ---

let made = 0;

// A dialog with `body` above its buttons. Answers what it was closed with, or null for Cancel.
//   accept   the text of the button that accepts; none for a dialog that's only closed
//   onaccept called with a function that shows an error. What it answers closes the dialog, unless
//            it's undefined; what it throws is shown, and the dialog stays
export function dialog(title, body, { accept = "", cancel = "Cancel", onaccept, look = "primary", broad = false, ready } = {}) {
  return new Promise((resolve) => {
    const error = el("div.error", { role: "alert" });
    const form = el("form", { method: "dialog", className: "body", id: `dialog-${(made += 1)}` }, body, error);
    const refuse = button(cancel, () => finish(null));
    const agree = accept ? el(`button.${look}`, { type: "submit" }, accept) : null;
    const shown = el(`dialog${broad ? ".broad" : ""}`, { "aria-label": title }, el("div.head", {}, title), form);
    const foot = el("div.foot", {}, el("span.grow"), agree, refuse);
    shown.append(foot);
    let over = false;

    function finish(result) {
      if (over) return;
      over = true;
      shown.close();
      shown.remove();
      resolve(result);
    }

    async function submit(event) {
      event.preventDefault();
      if (!agree || agree.disabled) return;
      agree.disabled = true;
      error.textContent = "";
      try {
        const result = onaccept ? await onaccept((text) => (error.textContent = text)) : true;
        if (result !== undefined) finish(result);
      } catch (failure) {
        error.textContent = failure.message || String(failure);
      } finally {
        agree.disabled = false;
      }
    }

    form.addEventListener("submit", submit);
    // The button is outside the form, so the body can scroll on its own.
    agree?.setAttribute("form", form.id);
    shown.addEventListener("cancel", (event) => {
      // As the button, which may do something else than close while the dialog is at work.
      event.preventDefault();
      refuse.click();
    });
    document.body.append(shown);
    shown.showModal();
    ready?.({ shown, foot, agree, refuse, finish });
    (form.querySelector("[autofocus], input:not([type=checkbox]), textarea, select") || agree || refuse).focus();
  });
}

// A question. `lines` are paragraphs.
export function ask(title, lines, accept, look = "primary") {
  return dialog(title, [lines].flat().map((line) => el("p", {}, line)), { accept, look });
}

export const field = (name, control) => el("label.field", {}, el("span", {}, name), control);

export async function copy(text) {
  try {
    await navigator.clipboard.writeText(text);
    toast("Copied", "ok");
  } catch {
    // No clipboard for a page on a plain http:// address: shown to be copied by hand.
    const shown = el("input", { value: text, readOnly: true });
    shown.addEventListener("focus", () => shown.select());
    await dialog("Copy", shown, { cancel: "Close" });
  }
}

// --- Menus ---

let open = null;

export function closeMenu() {
  open?.remove();
  open = null;
}

addEventListener("pointerdown", (event) => {
  if (open && !open.contains(event.target)) closeMenu();
});
addEventListener("resize", closeMenu);
addEventListener("blur", closeMenu);

// A menu at an element, or at a point {x, y}. An item is {text, checked, dot, title, disabled,
// onclick}, a string for a line of text, or null for a separator.
export function menu(at, items) {
  closeMenu();
  const back = document.activeElement;
  const entry = (item) => {
    if (item === null) return el("hr");
    if (typeof item === "string") return el("div.why", {}, item);
    const made = el("button", { type: "button", title: item.title, disabled: !!item.disabled, role: "menuitem" });
    const check = icon("check");
    if (!item.checked) check.classList.add("off");
    made.append(check);
    if (item.dot !== undefined) made.append(dot(item.dot));
    made.append(item.text);
    if (item.checked !== undefined) made.setAttribute("aria-checked", String(item.checked));
    made.addEventListener("click", () => {
      closeMenu();
      back?.focus?.();
      item.onclick();
    });
    return made;
  };
  open = el("div.menu", { role: "menu" }, items.map(entry));
  open.addEventListener("keydown", (event) => {
    const enabled = [...open.querySelectorAll("button:not(:disabled)")];
    const now = enabled.indexOf(document.activeElement);
    if (event.key === "Escape") {
      closeMenu();
      back?.focus?.();
    } else if (event.key === "ArrowDown") enabled[(now + 1) % enabled.length]?.focus();
    else if (event.key === "ArrowUp") enabled[(now - 1 + enabled.length) % enabled.length]?.focus();
    else return;
    event.preventDefault();
    event.stopPropagation();
  });
  document.body.append(open);
  const box = at instanceof Element ? at.getBoundingClientRect() : { left: at.x, bottom: at.y, top: at.y };
  const { offsetWidth: width, offsetHeight: height } = open;
  const below = box.bottom + 2 + height <= innerHeight;
  open.style.left = `${Math.max(4, Math.min(box.left, innerWidth - width - 4))}px`;
  open.style.top = `${Math.max(4, below ? box.bottom + 2 : box.top - height - 2)}px`;
  open.querySelector("button:not(:disabled)")?.focus();
}

const COLORS = ["green", "amber", "red", "blue", "grey"];
export const dot = (color) => el(`span.dot${COLORS.includes(color) ? "." + color : ""}`);

export function chip(kind, name, more = "") {
  return el(`span.chip${kind?.retired ? ".retired" : ""}`, { title: kind?.description || "" }, dot(kind?.color), name + more);
}

export function tabs(items, current) {
  return el("nav.tabs", {}, items.map(([text, to]) => {
    const made = el("button", { type: "button", onclick: () => (location.hash = to) }, text);
    if (text === current) made.classList.add("current");
    return made;
  }));
}
