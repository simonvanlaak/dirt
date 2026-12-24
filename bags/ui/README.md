# `@dirt/ui` — Typed, Z3-Verifiable Web UI Kit for Dirt

Replaces React + Tailwind + shadcn + Zod + Vite + npm with one typed, Z3-verifiable Dirt UI kit compiled to standalone WASM32.

## Contents

- **[ui.dirt](ui.dirt)** — Canonical Dirt source for `@dirt/ui` (design tokens, VNode/HTML/JSON renderer, `UiDom`/`UiMemDom`, typed validation, 20+ shadcn-style components, and 11 Z3 formal proofs).
- **[dirt_ui.bag](dirt_ui.bag)** — Published `DIRT_BAG_V1` content-addressed package (`needs=[]`, zero install scripts).
- **[dirt_ui.js](dirt_ui.js)** — Zero-dependency (~150-line) ES module WASM host + keyed DOM patcher with frame-arena heap reset (`dirt_wasm_heap_reset`).

## Usage

```bash
dirt bag add dirt.db dev bags/ui/dirt_ui.bag --ns Ui
dirt build-wasm dirt.db dev app.wasm
```

See [example/web_ui/](../../example/web_ui/README.md) for a complete runnable web app.
