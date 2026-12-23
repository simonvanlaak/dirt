export type JobState =
  | { tag: "Pending" }
  | { tag: "Running"; attempt: number }
  | { tag: "Done" }
  | { tag: "Cancelled" }
  | { tag: "Failed" };

export type JobEvent =
  | { tag: "Start" }
  | { tag: "Complete" }
  | { tag: "Cancel" }
  | { tag: "Retry" }
  | { tag: "LeaseExpired" };

export interface InvalidTransition {
  kind: "InvalidTransition";
  from: JobState;
  event: JobEvent;
}

export type Result<T, E> = { ok: true; value: T } | { ok: false; error: E };

export function transition(
  state: JobState,
  event: JobEvent,
  maxAttempts: number,
): Result<JobState, InvalidTransition> {
  const invalid = (): Result<JobState, InvalidTransition> => ({
    ok: false,
    error: { kind: "InvalidTransition", from: state, event },
  });

  switch (state.tag) {
    case "Done":
    case "Cancelled":
    case "Failed":
      return invalid();
    case "Pending":
      switch (event.tag) {
        case "Start":
          if (maxAttempts <= 0) {
            return invalid();
          }
          return { ok: true, value: { tag: "Running", attempt: 1 } };
        case "Cancel":
          return { ok: true, value: { tag: "Cancelled" } };
        case "Complete":
        case "Retry":
        case "LeaseExpired":
          return invalid();
      }
    case "Running":
      switch (event.tag) {
        case "Complete":
          return { ok: true, value: { tag: "Done" } };
        case "Cancel":
          return { ok: true, value: { tag: "Cancelled" } };
        case "Retry":
          if (state.attempt < maxAttempts) {
            return { ok: true, value: { tag: "Running", attempt: state.attempt + 1 } };
          }
          return invalid();
        case "LeaseExpired":
          if (state.attempt < maxAttempts) {
            return { ok: true, value: { tag: "Pending" } };
          }
          return { ok: true, value: { tag: "Failed" } };
        case "Start":
          return invalid();
      }
  }
}
