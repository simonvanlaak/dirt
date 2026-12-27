let total = 0;
for (let i = 0; i < 50000; i++) {
  const ev = {
    id: i,
    service: "checkout-api",
    level: "info",
    latency_us: i * 13 + 42,
    ok: (i % 2) === 0,
  };
  const encoded = JSON.stringify(ev);
  const parsed = JSON.parse(encoded);
  total += parsed.id + parsed.latency_us + (parsed.ok ? 1 : 0);
}
console.log(String(total));
