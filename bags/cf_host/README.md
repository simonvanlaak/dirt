# @dirt/cf-host

The compiler consumes this subset of `@dirt/cf`. Publish it from the same `Cf.Host.` definitions as the full bag. Worker applications import only `@dirt/cf`. Both packages contain the same host definitions, so importing both in one application creates duplicate names.

`Cf.Host.emit` generates the JSPI bridge and a versioned requirements header for the sliced Worker. It preserves streaming R2, D1, fetch and scheduled handlers. Keep the compiler and application bag in sync. A mismatched adapter fails the provider check.
