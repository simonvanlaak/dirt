import json

total = 0
for i in range(50_000):
    ev = {
        "id": i,
        "service": "checkout-api",
        "level": "info",
        "latency_us": i * 13 + 42,
        "ok": (i % 2) == 0,
    }
    encoded = json.dumps(ev, separators=(",", ":"))
    parsed = json.loads(encoded)
    total += parsed["id"] + parsed["latency_us"] + (1 if parsed["ok"] else 0)
print(total)
