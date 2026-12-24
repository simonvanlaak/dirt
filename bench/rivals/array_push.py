n = 2_000_000
arr = []
for i in range(n):
    arr.append(i * 3 + 1)
for i in range(n):
    arr[i] = arr[i] ^ (i * 7)
total = 0
for v in arr:
    total = (total + v) & 0xFFFFFFFFFFFFFFFF
print(total)
