export async function mountDirtApp(wasmUrl, rootEl, opts = {}) {
  const decoder = new TextDecoder("utf-8");
  const encoder = new TextEncoder();
  const resp = await fetch(wasmUrl);
  const bytes = await resp.arrayBuffer();
  const { instance } = await WebAssembly.instantiate(bytes, opts.imports || {});
  const ex = instance.exports;

  function readStr(ptr) {
    if (!ptr) return "";
    const len = ex.dirt_wasm_str_len(ptr);
    return decoder.decode(new Uint8Array(ex.memory.buffer, ptr, len));
  }

  function writeStr(str) {
    const encoded = encoder.encode(str);
    const ptr = ex.dirt_wasm_alloc(encoded.length + 1);
    const view = new Uint8Array(ex.memory.buffer, ptr, encoded.length + 1);
    view.set(encoded);
    view[encoded.length] = 0;
    return ptr;
  }

  function resetHeap() {
    if (ex.dirt_wasm_heap_reset) ex.dirt_wasm_heap_reset();
  }

  if (ex.ui_stylesheet && !document.getElementById("dirt-ui-tokens")) {
    const style = document.createElement("style");
    style.id = "dirt-ui-tokens";
    style.textContent = readStr(ex.ui_stylesheet());
    document.head.prepend(style);
    resetHeap();
  }

  function patchAttrs(el, attrs = {}) {
    const prev = new Set(Array.from(el.attributes).map((a) => a.name));
    for (const [k, v] of Object.entries(attrs)) {
      prev.delete(k);
      if (k === "value" && (el.tagName === "INPUT" || el.tagName === "TEXTAREA")) {
        if (document.activeElement !== el && el.value !== v) el.value = v;
      } else if (k === "checked" && el.tagName === "INPUT") {
        el.checked = v === "true" || v === "checked";
      } else if (k === "disabled" || k === "open") {
        if (v === "true" || v === k) el.setAttribute(k, "");
        else el.removeAttribute(k);
      } else if (el.getAttribute(k) !== v) {
        el.setAttribute(k, v);
      }
    }
    for (const old of prev) el.removeAttribute(old);
  }

  function bindEvents(el, events = {}) {
    el.__duiEvents = events;
    for (const evType of Object.keys(events)) {
      if (el.__duiBound && el.__duiBound.has(evType)) continue;
      if (!el.__duiBound) el.__duiBound = new Set();
      el.__duiBound.add(evType);
      el.addEventListener(evType, (e) => {
        const handlerId = el.__duiEvents && el.__duiEvents[evType];
        if (!handlerId) return;
        const payload =
          evType === "input"
            ? String(e.target.value ?? "")
            : evType === "change"
              ? String(e.target.type === "checkbox" ? e.target.checked : e.target.value ?? "")
              : "";
        dispatch(handlerId, payload);
      });
    }
  }

  function createDom(vnode) {
    if (vnode.tag === "#text") {
      return document.createTextNode(vnode.text || "");
    }
    const el = document.createElement(vnode.tag);
    el.__duiKey = vnode.key || "";
    patchAttrs(el, vnode.attrs);
    bindEvents(el, vnode.events);
    for (const ch of vnode.children || []) {
      el.appendChild(createDom(ch));
    }
    return el;
  }

  function patchDom(parent, dom, vnode) {
    if (!dom) {
      const n = createDom(vnode);
      parent.appendChild(n);
      return n;
    }
    if (vnode.tag === "#text") {
      if (dom.nodeType !== Node.TEXT_NODE) {
        const t = document.createTextNode(vnode.text || "");
        parent.replaceChild(t, dom);
        return t;
      }
      if (dom.nodeValue !== (vnode.text || "")) dom.nodeValue = vnode.text || "";
      return dom;
    }
    if (
      dom.nodeType !== Node.ELEMENT_NODE ||
      dom.tagName.toLowerCase() !== vnode.tag.toLowerCase() ||
      (dom.__duiKey || "") !== (vnode.key || "")
    ) {
      const n = createDom(vnode);
      parent.replaceChild(n, dom);
      return n;
    }
    patchAttrs(dom, vnode.attrs);
    bindEvents(dom, vnode.events);
    const nextChildren = vnode.children || [];
    const curChildren = Array.from(dom.childNodes);
    const maxLen = Math.max(curChildren.length, nextChildren.length);
    for (let i = 0; i < maxLen; i++) {
      if (i >= nextChildren.length) {
        dom.removeChild(curChildren[i]);
      } else {
        patchDom(dom, curChildren[i], nextChildren[i]);
      }
    }
    return dom;
  }

  let currentTree = null;
  let stateJson = readStr(ex.app_init_state());
  resetHeap();

  function render() {
    const pSt = writeStr(stateJson);
    const vnodeJson = readStr(ex.app_view(pSt));
    resetHeap();
    const vnode = JSON.parse(vnodeJson);
    if (vnode.attrs && vnode.attrs["data-theme"]) {
      document.documentElement.setAttribute("data-theme", vnode.attrs["data-theme"]);
    }
    currentTree = patchDom(rootEl, currentTree, vnode);
  }

  function dispatch(eventId, payload = "") {
    const pSt = writeStr(stateJson);
    const pEv = writeStr(eventId);
    const pVal = writeStr(payload);
    stateJson = readStr(ex.app_update(pSt, pEv, pVal));
    resetHeap();
    render();
  }

  render();
  return { dispatch, getState: () => stateJson, exports: ex };
}
