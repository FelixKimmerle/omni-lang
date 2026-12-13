-- A tour of the Lua subset that examples/lua/lua.lang defines.

-- Recursion and globals
function fib(n)
  if n < 2 then return n end
  return fib(n - 1) + fib(n - 2)
end
print("fib(20) = " .. fib(20))

-- Closures: each counter keeps its own `count`
local function counter()
  local count = 0
  return function()
    count = count + 1
    return count
  end
end
local a = counter()
local b = counter()
a() a()
print("counters:", a(), b())

-- Closures created in a loop capture a fresh loop variable each time
local fs = {}
for i = 1, 3 do
  fs[i] = function() return i * 10 end
end
print("loop closures:", fs[1](), fs[2](), fs[3]())

-- Higher-order functions on tables used as arrays
local function map(f, t)
  local result = {}
  for i = 1, #t do result[i] = f(t[i]) end
  return result
end
local squares = map(function(x) return x ^ 2 end, {1, 2, 3, 4, 5})
print("squares:", squares)

-- Tables as records, and methods with `:`
Account = {balance = 0}
function Account.new(owner)
  return {owner = owner, balance = 0, deposit = Account.deposit, report = Account.report}
end
function Account:deposit(amount)
  self.balance = self.balance + amount
  return self
end
function Account:report()
  return self.owner .. " has " .. self.balance
end
local acc = Account.new("Ada")
acc:deposit(100):deposit(23)
print(acc:report())

-- while, break, elseif
local n = 0
while true do
  n = n + 1
  if n % 15 == 0 then
    print(n, "FizzBuzz")
    break
  elseif n % 5 == 0 then
    print(n, "Buzz")
  end
end

-- for with a step, and string building
local s = ""
for i = 10, 1, -3 do s = s .. i .. " " end
print("countdown: " .. s)
print(type(acc), type(print), not nil, 7 // 2, -2 ^ 2)

--[[ Long brackets: a comment over
     several lines. ]]
local poem = [==[
a long string, in which ]] is just text]==]
print(poem, #[[abc]])
