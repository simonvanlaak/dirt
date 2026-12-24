# Dirt Web UI Example (`@dirt/ui`)

A complete interactive web application built **entirely in Dirt** using `@dirt/ui` (`bags/ui/dirt_ui.bag`) — zero React, zero Tailwind, zero shadcn, zero Zod, zero Vite, zero `node_modules`.

## Build & Run

```bash
# 1. Create a fresh DB, import @dirt/ui bag + app source
dirt init /tmp/web_ui.db
dirt branch create /tmp/web_ui.db dev main
dirt bag add /tmp/web_ui.db dev bags/ui/dirt_ui.bag --ns Ui
dirt import /tmp/web_ui.db dev example/web_ui/web_ui.dirt --msg "add web_ui app"

# 2. Prove all Z3 laws and compile standalone WASM32
dirt build-wasm /tmp/web_ui.db dev example/web_ui/web_ui.wasm

# 3. Serve locally (any static HTTP server)
python3 -m http.server 8080
# Open http://localhost:8080/example/web_ui/
```

## What's Verified

- **11 Z3 formal proofs** from `@dirt/ui` (tab/select bounds, progress clamping, dialog state transitions, toast cap, validation bounds) + app-level Z3 laws.
- **Headless `UiMemDom` `host_test`s** exercising form validation, tab navigation, modal open/close, and VNode JSON rendering with no browser required.
- **Standalone WASM32 binary** executing in any browser or Node `WebAssembly.instantiate` with frame-arena heap reset (`dirt_wasm_heap_reset`).
