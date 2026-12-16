// The asset server's API (/api/v1), with the login. One function for each call the page makes.

import { folderOf, nameOf } from "./dom.js";

// The page is at <server>/ui/, whatever path a proxy has the server under.
const ROOT = new URL("../../api/v1", import.meta.url).href;
const KEPT = "usdcc.assets.token";

export const ORIGIN = location.origin;

export class Refused extends Error {
  constructor(status, code, message) {
    super(message);
    this.status = status;
    this.code = code;
  }
}

// --- The login: for this tab, and gone with it ---

let token = "";
try {
  token = sessionStorage.getItem(KEPT) || "";
} catch {
  // A browser that keeps nothing: the token is typed again after a reload.
}
let whenRefused = () => {};

export const hasToken = () => token !== "";
export const onLoggedOut = (call) => (whenRefused = call);

export function setToken(value) {
  token = value;
  try {
    if (value) sessionStorage.setItem(KEPT, value);
    else sessionStorage.removeItem(KEPT);
  } catch {
    // As above.
  }
}

// --- A call ---

const path = (text) => text.split("/").map(encodeURIComponent).join("/");
const library = (name) => `/libraries/${encodeURIComponent(name)}`;

async function call(method, where, { body, query, headers } = {}) {
  const sentWith = token;
  const asked = new URLSearchParams(Object.entries(query || {}).filter(([, value]) => value !== undefined && value !== ""));
  let answered;
  try {
    answered = await fetch(ROOT + where + (asked.size ? `?${asked}` : ""), {
      method,
      headers: {
        Authorization: `Bearer ${token}`,
        ...(body === undefined ? {} : { "Content-Type": "application/json" }),
        ...headers,
      },
      body: body === undefined ? undefined : JSON.stringify(body),
      cache: "no-store",
      credentials: "omit",
    });
  } catch {
    throw new Refused(0, "away", "The server isn't answering");
  }
  const text = await answered.text();
  let said = null;
  try {
    said = text ? JSON.parse(text) : null;
  } catch {
    // Not the server's own answer, but a proxy's.
  }
  if (!answered.ok) {
    // An answer to the login that was is no news of the one there is.
    if (answered.status === 401 && sentWith && sentWith === token) whenRefused(said?.message);
    throw new Refused(answered.status, said?.code || "refused", said?.message || `The server answered ${answered.status}`);
  }
  return said;
}

export const info = () => call("GET", "");

// --- A library's files ---

export const tree = (name, folder, { after, label, limit } = {}) =>
  call("GET", `${library(name)}/tree/${path(folder)}`, { query: { after, label, limit } });
export const urls = (name, paths, download = false) =>
  call("POST", `${library(name)}/urls`, { body: { paths, download } });
export const uploads = (name, files) => call("POST", `${library(name)}/uploads`, { body: { files } });
export const remove = (name, paths) => call("POST", `${library(name)}/remove`, { body: { paths } });
export const removing = (name, id) => call("GET", `${library(name)}/removes/${encodeURIComponent(id)}`);

// --- Revisions and labels ---

export const history = (name, file) => call("GET", `${library(name)}/revisions/${path(file)}`);
export const publishFile = (name, file, note) => call("POST", `${library(name)}/revisions/${path(file)}`, { body: { note } });

// Publishes files of any folders. Those of one folder are one publish. Answers what was made, what
// hadn't changed, and the folders that were refused, each with why.
export async function publish(name, files, note) {
  const folders = new Map();
  for (const file of files) folders.set(folderOf(file), [...(folders.get(folderOf(file)) || []), nameOf(file)]);
  const done = { published: [], unchanged: [], refused: [] };
  for (const [folder, names] of folders) {
    try {
      const said = await call("POST", `${library(name)}/revisions/${path(folder)}`, { body: { note, files: names } });
      done.published.push(...said.published);
      done.unchanged.push(...said.unchanged);
    } catch (failure) {
      done.refused.push([folder, names, failure.message]);
    }
  }
  return done;
}

export const labels = (name) => call("GET", `${library(name)}/labels`);
export const setLabels = (name, kinds, etag) =>
  call("PUT", `${library(name)}/labels`, { body: { labels: kinds }, headers: etag ? { "If-Match": etag } : {} });
export const putLabel = (name, label, file, revision) =>
  call("PUT", `${library(name)}/labels/${encodeURIComponent(label)}/${path(file)}`, { body: { revision } });
export const removeLabel = (name, label, file, revision) =>
  call("DELETE", `${library(name)}/labels/${encodeURIComponent(label)}/${path(file)}`, { query: { revision } });

// --- The server: users and libraries ---

const user = (name) => `/users/${encodeURIComponent(name)}`;

export const users = () => call("GET", "/users");
export const addUser = (name, libraries, note) => call("POST", "/users", { body: { name, libraries, note } });
export const setRights = (name, libraries) => call("PUT", `${user(name)}/libraries`, { body: { libraries } });
export const addToken = (name, note) => call("POST", `${user(name)}/tokens`, { body: { note } });
export const removeToken = (name, id) => call("DELETE", `${user(name)}/tokens/${encodeURIComponent(id)}`);
export const removeUser = (name) => call("DELETE", user(name));

export const libraries = () => call("GET", "/libraries", { query: { origin: ORIGIN } });
export const addLibrary = (name, existing) => call("POST", "/libraries", { body: { name, existing, origin: ORIGIN } });
export const takeOff = (name) => call("DELETE", library(name));
export const scan = (name) => call("POST", `${library(name)}/scan`);
export const allowUploads = (name) => call("POST", `${library(name)}/allow-uploads`, { body: { origin: ORIGIN } });
