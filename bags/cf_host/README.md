# @dirt/cf-host

The compiler consumes this subset of `@dirt/cf`. Publish it from the same `Cf.Host.` definitions as the full bag. Worker applications import only `@dirt/cf`. Both packages contain the same host definitions, so importing both in one application creates duplicate names.

`Cf.Host.render` generates the JSPI bridge and a v2 header listing the required binding names for the sliced Worker. It preserves streaming R2, D1, fetch and scheduled handlers. Keep the compiler and application bag in sync. A mismatched adapter fails the provider check.

Use `Cf.Host.observed(db,bucket)` with the same comma-separated binding
names as `Cf.Host.render` for structured fetch and scheduled logs. This
variant reports only operation, phase, duration and status. An unhandled
exception is reported and rethrown with a constant message.
