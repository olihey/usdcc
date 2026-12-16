// Who is logged in, and what the server said it is.

import * as api from "./api.js";

export const state = {
  info: null,
  // Each library's list of labels, as read. Asked again when a library is opened.
  labels: new Map(),
};

export const libraryInfo = (name) => state.info?.libraries.find((one) => one.name === name);
export const may = (library, right) => !!libraryInfo(library)?.rights.includes(right);
export const readable = () => (state.info?.libraries || []).filter((one) => one.rights.includes("read"));
export const runs = () => (state.info?.libraries || []).filter((one) => one.rights.includes("admin"));
export const kindOf = (library, name) => state.labels.get(library)?.labels.find((kind) => kind.name === name);

export async function readInfo() {
  state.info = await api.info();
}

export async function readLabels(library) {
  const found = await api.labels(library);
  state.labels.set(library, found);
  return found;
}
