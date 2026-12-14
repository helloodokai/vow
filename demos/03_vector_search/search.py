"""The same scoring loop in plain Python, which is what an agent would usually write. Run: python3 search.py 20000"""
import random
import sys
import time

n, d = int(sys.argv[1]), 256
random.seed(1)


def unit():
    v = [random.uniform(-1, 1) for _ in range(d)]
    s = sum(x * x for x in v) ** 0.5
    return [x / s for x in v]


docs = [unit() for _ in range(n)]
q = unit()
t0 = time.perf_counter()
scores = [sum(a * b for a, b in zip(doc, q)) for doc in docs]
t1 = time.perf_counter()
top = sorted(range(n), key=lambda i: -scores[i])[:5]
print("top 5:", top)
print(f"scored {n} docs x {d} dims in {(t1 - t0) * 1000:.2f} ms")
