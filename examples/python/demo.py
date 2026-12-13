# A tour of the Python-like language. Run with:
#     omni examples/python/python.lang examples/python/demo.py

def fib(n):
    if n < 2:
        return n
    return fib(n - 1) + fib(n - 2)

print("fib(20) =", fib(20))


# Closures: the lambda keeps n alive after adder has returned.
def adder(n):
    return lambda x: x + n

add5 = adder(5)
print(add5(10), adder(1)(1))


def is_prime(n):
    if n < 2:
        return False
    d = 2
    while d * d <= n:
        if n % d == 0:
            return False
        d += 1
    return True

primes = []
for n in range(50):
    if is_prime(n):
        primes.append(n)
print("primes:", primes)
print("how many:", len(primes), "the largest:", primes[-1])


def describe(n):
    if n == 0:
        return "zero"
    elif n % 2 == 0:
        return "even"
    else:
        return "odd"

for k in range(4):
    print(k, describe(k), "big" if k > 1 else "small")


# Lists are passed by reference.
def bubble_sort(items):
    n = len(items)
    for i in range(n):
        for j in range(n - 1 - i):
            if items[j] > items[j + 1]:
                swap = items[j]
                items[j] = items[j + 1]
                items[j + 1] = swap
    return items

print(bubble_sort([5, 2, 9, 1, 7]))


ages = {"ada": 36, "alan": 41}
ages["grace"] = 85
for name in ages:
    print(name, "is", ages[name])
print(ages, ages.get("bob", "unknown"), len(ages))


# Inside brackets, newlines do not end the line.
matrix = [
    [1, 2, 3],
    [4, 5, 6]
]
total = 0
for row in matrix:
    for x in row:
        total += x
print("total:", total, "matrix:", matrix)


def apply_twice(f, x):
    return f(f(x))

print(apply_twice(lambda v: v * 3, 7), 2 ** 10, 17 // 5, not None, [None, True, "a"])

count = 0
def bump():
    count = 100        # a new local: the global count stays 0
    return count
print(bump(), count)

# f-strings: the lexer switches between text and code (lexer modes)
scores = {"ada": 3, "bob": 5}
for name in scores:
    print(f"{name} scored {scores[name]}, doubled {2 * scores[name]}")
