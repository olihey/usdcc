// Elements made by hand. What a server or a user said is only ever text: nothing here takes HTML.

// An element: `el("button.primary", {title: "…", onclick: …}, "Text", another)`. A property of the
// element is set as one, anything else as an attribute; null and false children are left out.
export function el(what, properties = {}, ...children) {
  const [tag, ...classes] = what.split(".");
  const made = document.createElement(tag || "div");
  if (classes.length) made.className = classes.join(" ");
  for (const [name, value] of Object.entries(properties)) {
    if (value === undefined || value === null) continue;
    if (name in made && name !== "list") made[name] = value;
    else made.setAttribute(name, value);
  }
  made.append(...children.flat().filter((child) => child !== null && child !== undefined && child !== false));
  return made;
}

export const icon = (name) => el(`span.icon.icon-${name}`, { "aria-hidden": "true" });

export function button(text, onclick, { look = "", sign = "", title = "", disabled = false } = {}) {
  const made = el(`button${look ? "." + look : ""}`, { type: "button", onclick, title, disabled });
  if (sign) made.append(icon(sign));
  if (text) made.append(text);
  else made.setAttribute("aria-label", title);
  return made;
}

export function fill(parent, ...children) {
  parent.replaceChildren(...children.flat().filter((child) => child !== null && child !== undefined && child !== false));
  return parent;
}

const UNITS = ["B", "KB", "MB", "GB", "TB"];

export function size(bytes) {
  let at = 0;
  let value = bytes;
  while (value >= 1024 && at < UNITS.length - 1) {
    value /= 1024;
    at += 1;
  }
  return `${at === 0 || value >= 100 ? Math.round(value) : value.toFixed(1)} ${UNITS[at]}`;
}

const DAY = new Intl.DateTimeFormat(undefined, { dateStyle: "medium", timeStyle: "short" });

export function when(iso) {
  const time = new Date(iso);
  return Number.isNaN(time.getTime()) ? "" : DAY.format(time);
}

export const count = (number, one, many = one + "s") => `${number.toLocaleString()} ${number === 1 ? one : many}`;

export const nameOf = (path) => path.slice(path.lastIndexOf("/") + 1);
export const folderOf = (path) => path.slice(0, Math.max(0, path.lastIndexOf("/")));
export const join = (folder, name) => (folder ? `${folder}/${name}` : name);
