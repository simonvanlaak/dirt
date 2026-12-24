const n = 2000000;
const arr = [];
for (let i = 0; i < n; i++) {
  arr.push(i * 3 + 1);
}
for (let i = 0; i < n; i++) {
  arr[i] = arr[i] ^ (i * 7);
}
let total = 0n;
for (let i = 0; i < n; i++) {
  total += BigInt(arr[i] >>> 0);
}
console.log(total.toString());
