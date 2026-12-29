# @dirt/verify

Property tests, differential tests and finite model checks in pure Dirt. The bag has no extern layers.

Dirt has no function values, so the code under test is a layer of a `Verify` effect. A driver runs it and returns a `Verify.Verdict`.

```dirt
layer AddCommutes : Verify.Property {
    fn check(t: Verify.Trial) -> Verify.Trial {
        let (a, t) = Verify.int(t, 0, 1000);
        let (b, t) = Verify.int(t, 0, 1000);
        Verify.compare(t, "add", add(a, b).to_string(), add(b, a).to_string())
    }
}
fn main() -> u64 { provide { RealIo, AddCommutes } {
    let v = Verify.property(1, 200);
    let _ = Io.println(Verify.render(v));
    if Verify.ok(v) { 0 } else { 1 }
} }
```

Every draw and check returns the next trial. Rebind `t` each time.

## Verdicts

| Verdict | Meaning | `Verify.ok` |
| --- | --- | --- |
| `Proved` | Every reachable state of the finite model was checked | true |
| `Bounded(n)` | The state or depth limit stopped the search after n states | true |
| `Sampled(n)` | n trials or steps passed. This is evidence, not proof | true |
| `Violated: message [replay token]` | A counterexample. Model runs show the action trace and have no token | false |
| `Unknown: reason` | Nothing was decided | false |

## Properties

| Call | Effect |
| --- | --- |
| `Verify.int(t, low, high)`, `bool(t)`, `pick(t, count)` | Draw one value. Bounds are inclusive. `pick` returns 0 to count - 1 and discards the trial if count is 0 |
| `Verify.ints(t, max_len, low, high)`, `text(t, max_len)` | Draw a vector or printable ASCII text |
| `Verify.assume(t, cond)` | Discard the trial if false. The rest of `check` still runs |
| `Verify.always(t, name, cond)` | Fail the trial if false |
| `Verify.compare(t, name, expected, actual)` | Fail the trial if the two results differ. Use it to compare two implementations |
| `Verify.sometimes(t, name, cond)` | Must be true in at least one trial |
| `Verify.reachable(t, name)` | Mark a place as reached |
| `Verify.property(seed, trials)` | Run the property. The same seed gives the same verdict |
| `Verify.property_reaching(seed, trials, names)` | Also require every listed mark to be hit. A `reachable` mark that never runs is known only from this list |
| `Verify.replay(token)` | Run one recorded trial. `Unknown` if the property no longer draws exactly that tape |

The first failure is shrunk by deleting and lowering draws for up to 5000 runs. The result is small, but not always the smallest possible. The verdict is `Unknown` if a mark was never hit, or if 10 attempts per requested trial did not give enough accepted trials. A trial that checks nothing is not accepted.

## Models

`Verify.Model` has `init`, `actions`, `step` and `holds`. A state is a `Vec<u64>`, an action is a name, and `step` returns `None` for an action that is not enabled.

- `Verify.explore(max_states, max_depth)` searches breadth first, so a broken `holds` comes with a shortest trace.
- `Verify.conform(max_states, max_depth)` also needs a `Verify.Subject` layer. It runs the implementation from the start along one shortest path to each model step and compares states. It does not try actions that the model does not enable. A step deeper than `max_depth`, or to a new state after `max_states` is full, is not compared or counted. `Unknown` if no action was compared.

## Evidence

Laws prove that draws stay in bounds, that shrinking never keeps a larger tape or a different failure, that a decoded token encodes to the same text, that `pick` never passes with an index out of range, that a drifted replay is never ok, that a state left out by a limit prevents `Proved`, and that a failed, short or vacuous run is never ok. The other direction, that decoding an encoded tape returns the tape, is sampled in `Test.Verify.selftest_own_rules`, because the prover does not model number parsing.
