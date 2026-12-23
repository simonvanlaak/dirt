import { describe, it } from "node:test";
import assert from "node:assert/strict";
import { transition, type JobEvent, type JobState } from "./transition.ts";

const ALL_EVENTS: readonly JobEvent[] = [
  { tag: "Start" },
  { tag: "Complete" },
  { tag: "Cancel" },
  { tag: "Retry" },
  { tag: "LeaseExpired" },
];

describe("Plow transition", () => {
  it("Done is terminal for all events", () => {
    const state: JobState = { tag: "Done" };
    for (const event of ALL_EVENTS) {
      const res = transition(state, event, 3);
      assert.deepEqual(res, {
        ok: false,
        error: { kind: "InvalidTransition", from: state, event },
      });
    }
  });

  it("Cancelled is terminal for all events", () => {
    const state: JobState = { tag: "Cancelled" };
    for (const event of ALL_EVENTS) {
      const res = transition(state, event, 3);
      assert.deepEqual(res, {
        ok: false,
        error: { kind: "InvalidTransition", from: state, event },
      });
    }
  });

  it("Failed is terminal for all events", () => {
    const state: JobState = { tag: "Failed" };
    for (const event of ALL_EVENTS) {
      const res = transition(state, event, 3);
      assert.deepEqual(res, {
        ok: false,
        error: { kind: "InvalidTransition", from: state, event },
      });
    }
  });

  it("Pending + Start -> Running(1) when maxAttempts > 0", () => {
    const res = transition({ tag: "Pending" }, { tag: "Start" }, 3);
    assert.deepEqual(res, { ok: true, value: { tag: "Running", attempt: 1 } });
  });

  it("Pending + Start -> InvalidTransition when maxAttempts <= 0", () => {
    for (const maxAttempts of [0, -1]) {
      const res = transition({ tag: "Pending" }, { tag: "Start" }, maxAttempts);
      assert.deepEqual(res, {
        ok: false,
        error: {
          kind: "InvalidTransition",
          from: { tag: "Pending" },
          event: { tag: "Start" },
        },
      });
    }
  });

  it("Pending + Cancel -> Cancelled", () => {
    const res = transition({ tag: "Pending" }, { tag: "Cancel" }, 3);
    assert.deepEqual(res, { ok: true, value: { tag: "Cancelled" } });
  });

  it("Pending rejects Complete, Retry, and LeaseExpired", () => {
    const state: JobState = { tag: "Pending" };
    for (const tag of ["Complete", "Retry", "LeaseExpired"] as const) {
      const event: JobEvent = { tag };
      const res = transition(state, event, 3);
      assert.deepEqual(res, {
        ok: false,
        error: { kind: "InvalidTransition", from: state, event },
      });
    }
  });

  it("Running + Complete -> Done and Running + Cancel -> Cancelled", () => {
    assert.deepEqual(
      transition({ tag: "Running", attempt: 1 }, { tag: "Complete" }, 3),
      { ok: true, value: { tag: "Done" } },
    );
    assert.deepEqual(
      transition({ tag: "Running", attempt: 1 }, { tag: "Cancel" }, 3),
      { ok: true, value: { tag: "Cancelled" } },
    );
    assert.deepEqual(
      transition({ tag: "Running", attempt: 1 }, { tag: "Start" }, 3),
      {
        ok: false,
        error: {
          kind: "InvalidTransition",
          from: { tag: "Running", attempt: 1 },
          event: { tag: "Start" },
        },
      },
    );
  });

  it("Running + Retry increments attempt when attempt < maxAttempts", () => {
    assert.deepEqual(
      transition({ tag: "Running", attempt: 1 }, { tag: "Retry" }, 3),
      { ok: true, value: { tag: "Running", attempt: 2 } },
    );
    assert.deepEqual(
      transition({ tag: "Running", attempt: 2 }, { tag: "Retry" }, 3),
      { ok: true, value: { tag: "Running", attempt: 3 } },
    );
  });

  it("Running + Retry fails when attempt >= maxAttempts", () => {
    for (const attempt of [3, 4]) {
      const state: JobState = { tag: "Running", attempt };
      const event: JobEvent = { tag: "Retry" };
      const res = transition(state, event, 3);
      assert.deepEqual(res, {
        ok: false,
        error: { kind: "InvalidTransition", from: state, event },
      });
    }
  });

  it("Running + LeaseExpired requeues to Pending when attempt < maxAttempts", () => {
    assert.deepEqual(
      transition({ tag: "Running", attempt: 1 }, { tag: "LeaseExpired" }, 3),
      { ok: true, value: { tag: "Pending" } },
    );
    assert.deepEqual(
      transition({ tag: "Running", attempt: 2 }, { tag: "LeaseExpired" }, 3),
      { ok: true, value: { tag: "Pending" } },
    );
  });

  it("Running + LeaseExpired transitions to Failed when attempt >= maxAttempts", () => {
    for (const attempt of [3, 4]) {
      assert.deepEqual(
        transition({ tag: "Running", attempt }, { tag: "LeaseExpired" }, 3),
        { ok: true, value: { tag: "Failed" } },
      );
    }
  });
});
