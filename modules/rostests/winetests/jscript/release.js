/*
 * Tests for what script sees that runs while an old value is released
 * Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

/* watchRelease(f) returns an object of the host that calls f when its last reference is released */
var calls = 0;

function grow(obj) {
    for(var i = 0; i < 100; i++)
        obj["p" + i] = i;
}

(function() {
    var o = {};
    calls = 0;
    o.x = watchRelease(function() {
        calls++;
        ok(o.x === 2, "put: o.x = " + o.x);
        grow(o);
    });
    o.x = 2;
    ok(calls === 1, "put: calls = " + calls);
    ok(o.x === 2, "put: o.x after = " + o.x);
    ok(o.p99 === 99, "put: o.p99 = " + o.p99);

    o.x = watchRelease(function() {
        calls++;
        o.x = 4;
    });
    o.x = 3;
    ok(calls === 2, "second put: calls = " + calls);
    ok(o.x === 4, "second put: o.x = " + o.x);
})();

(function() {
    var o = {};
    calls = 0;
    o.x = watchRelease(function() {
        calls++;
        ok(!("x" in o), "delete: x is there");
        o.x = 5;
        grow(o);
    });
    delete o.x;
    ok(calls === 1, "delete: calls = " + calls);
    ok(o.x === 5, "delete: o.x = " + o.x);
})();

(function() {
    var a = [1];
    calls = 0;
    a[1] = watchRelease(function() {
        calls++;
        ok(a[1] === "b", "array: a[1] = " + a[1]);
        ok(a.length === 2, "array: length = " + a.length);
        a.push("c");
    });
    a[1] = "b";
    ok(calls === 1, "array: calls = " + calls);
    ok(a.join() === "1,b,c", "array: a = " + a.join());
})();

(function() {
    var v = watchRelease(function() {
        calls++;
        ok(v === 1, "variable: v = " + v);
        v = 2;
    });
    calls = 0;
    v = 1;
    ok(calls === 1, "variable: calls = " + calls);
    ok(v === 2, "variable: v after = " + v);
})();

(function() {
    var get, set;
    (function() {
        var v = watchRelease(function() {
            calls++;
            ok(get() === 1, "closure: v = " + get());
        });
        get = function() { return v; };
        set = function(n) { v = n; };
    })();
    calls = 0;
    set(1);
    ok(calls === 1, "closure: calls = " + calls);
    ok(get() === 1, "closure: v after = " + get());
})();

(function() {
    var args;
    calls = 0;
    (function(a) {
        args = arguments;
        arguments[0] = 1;
        ok(calls === 1, "arguments: calls = " + calls);
        ok(a === 1, "arguments: a = " + a);
    })(watchRelease(function() {
        calls++;
        ok(args[0] === 1, "arguments: args[0] = " + args[0]);
    }));
})();

(function() {
    var re = /a/g;
    calls = 0;
    re.lastIndex = watchRelease(function() {
        calls++;
        ok(re.lastIndex === 1, "lastIndex = " + re.lastIndex);
        re.lastIndex = 2;
    });
    re.lastIndex = 1;
    ok(calls === 1, "lastIndex: calls = " + calls);
    ok(re.lastIndex === 2, "lastIndex after = " + re.lastIndex);
    ok(re.exec("aab") === null, "exec starts before lastIndex");

    re.lastIndex = 0;
    calls = 0;
    re.lastIndex = watchRelease(function() {
        calls++;
        ok(re.lastIndex === 4, "exec: lastIndex = " + re.lastIndex);
    });
    ok(re.exec("bbba") != null, "exec: no match");
    ok(calls === 1, "exec: calls = " + calls);
})();

(function() {
    calls = 0;
    (function() {
        return watchRelease(function() {
            calls++;
            ok((function() { return "r"; })() === "r", "result: wrong value");
        });
    })();
    ok((function() { return 7; })() === 7, "result: wrong value after");
    ok(calls === 1, "result: calls = " + calls);
})();

(function() {
    var o = {};
    o.self = o;
    o.x = watchRelease(function() {
        calls++;
        grow({});
    });
    calls = 0;
    o = null;
    CollectGarbage();
    ok(calls === 1, "collect: calls = " + calls);
})();

if("__proto__" in {}) (function() {
    var o = {}, p = {x: 1};
    calls = 0;
    p.w = watchRelease(function() {
        calls++;
        ok(o.x === 2, "prototype: o.x = " + o.x);
        ok(o.y === 3, "prototype: o.y = " + o.y);
        ok(!("w" in o), "prototype: w is there");
        grow(o);
    });
    o.__proto__ = p;
    ok(o.x === 1, "prototype: o.x before = " + o.x);
    p = null;
    o.__proto__ = {y: 3, x: 2};
    ok(calls === 1, "prototype: calls = " + calls);
    ok(o.x === 2, "prototype: o.x after = " + o.x);
    ok(o.p99 === 99, "prototype: o.p99 = " + o.p99);

    p = {x: 4};
    p.w = watchRelease(function() {
        calls++;
        ok(o.x === undefined, "no prototype: o.x = " + o.x);
    });
    o.__proto__ = p;
    p = null;
    calls = 0;
    o.__proto__ = null;
    ok(calls === 1, "no prototype: calls = " + calls);
})();

if(Object.defineProperty && invokeVersion >= 2) (function() {
    var o = {}, f;

    calls = 0;
    Object.defineProperty(o, "x", {configurable: true, enumerable: true, writable: true, value: watchRelease(function() {
        calls++;
        ok(o.x === 6, "define value: o.x = " + o.x);
        grow(o);
    })});
    Object.defineProperty(o, "x", {value: 6});
    ok(calls === 1, "define value: calls = " + calls);
    ok(o.x === 6, "define value: o.x after = " + o.x);

    calls = 0;
    o.x = watchRelease(function() {
        calls++;
        ok(o.x === 7, "define getter: o.x = " + o.x);
    });
    Object.defineProperty(o, "x", {get: function() { return 7; }});
    ok(calls === 1, "define getter: calls = " + calls);

    calls = 0;
    f = function() { return 8; };
    f.w = watchRelease(function() {
        calls++;
        ok(o.x === 9, "replace getter: o.x = " + o.x);
        grow(o);
    });
    Object.defineProperty(o, "x", {get: f});
    f = null;
    Object.defineProperty(o, "x", {get: function() { return 9; }});
    CollectGarbage();
    ok(calls === 1, "replace getter: calls = " + calls);
    ok(o.x === 9, "replace getter: o.x after = " + o.x);

    calls = 0;
    o.y = watchRelease(function() {
        calls++;
        o.y = "again";
    });
    Object.defineProperty(o, "y", {value: 10, writable: false});
    ok(calls === 1, "define read-only: calls = " + calls);
    ok(o.y === 10, "define read-only: o.y = " + o.y);
})();

if(typeof Map === "function") (function() {
    var m = new Map(), s = new Set(), w = new WeakMap(), key = {}, seen;

    calls = 0;
    m.set("a", watchRelease(function() {
        calls++;
        ok(m.get("a") === 1, "map set: a = " + m.get("a"));
        m.set("b", 2);
    }));
    m.set("a", 1);
    ok(calls === 1, "map set: calls = " + calls);
    ok(m.size === 2, "map set: size = " + m.size);

    calls = 0;
    m.set("c", watchRelease(function() {
        calls++;
        ok(!m.has("c"), "map delete: c is there");
        m.set("c", 3);
    }));
    m["delete"]("c");
    ok(calls === 1, "map delete: calls = " + calls);
    ok(m.get("c") === 3, "map delete: c = " + m.get("c"));

    calls = 0;
    m.clear();
    m.set("a", watchRelease(function() {
        calls++;
        ok(!m.has("a"), "map clear: a is there");
        m["delete"]("b");
    }));
    m.set("b", 2);
    m.set("c", 3);
    m.clear();
    ok(calls === 1, "map clear: calls = " + calls);
    ok(m.size === 0, "map clear: size = " + m.size);

    calls = 0;
    seen = "";
    m.set("a", watchRelease(function() {
        calls++;
        m["delete"]("b");
    }));
    m.set("b", 2);
    m.set("c", 3);
    m.forEach(function(value, name) {
        seen += name;
        if(name === "a")
            m["delete"]("a");
    });
    ok(calls === 1, "map forEach: calls = " + calls);
    ok(seen === "ac", "map forEach: seen = " + seen);
    ok(m.size === 1, "map forEach: size = " + m.size);

    calls = 0;
    m.set("c", watchRelease(function() { calls++; }));
    m.forEach(function(value, name) {
        m.set("c", 4);
        ok(calls === 0, "map forEach value: calls = " + calls);
        ok(typeof value === "object", "map forEach value: " + typeof value);
        value = null;
    });
    ok(calls === 1, "map forEach value: calls after = " + calls);

    calls = 0;
    seen = 0;
    m.clear();
    m.set("a", 1);
    m.set("b", 2);
    m.forEach(function() {
        seen++;
        m.clear();
    });
    ok(seen === 1, "map clear in forEach: seen = " + seen);
    ok(m.size === 0, "map clear in forEach: size = " + m.size);

    calls = 0;
    s.add(watchRelease(function() {
        calls++;
        ok(s.size === 0, "set clear: size = " + s.size);
        s.add(1);
        s["delete"](1);
    }));
    s.clear();
    ok(calls === 1, "set clear: calls = " + calls);

    calls = 0;
    w.set(key, watchRelease(function() {
        calls++;
        ok(w.get(key) === 1, "weak map set: value = " + w.get(key));
    }));
    w.set(key, 1);
    ok(calls === 1, "weak map set: calls = " + calls);

    calls = 0;
    w.set(key, watchRelease(function() {
        calls++;
        ok(!w.has(key), "weak map delete: key is there");
    }));
    w["delete"](key);
    ok(calls === 1, "weak map delete: calls = " + calls);
})();

/* the frame of a function that ends is not found any more */
(function() {
    var inner = {}, seen = 0;

    function released() {
        var caller = arguments.caller;
        seen++;
        ok(!caller || caller[0] !== inner, "function end: the function is still found");
    }

    function f(x) {
        var l = watchRelease(released);
        return 7;
    }

    function g(x) {
        var l = watchRelease(released);
        inner.keep = function() { return x; };
        throw 8;
    }

    ok(f(inner) === 7, "f does not return 7");
    ok(seen === 1, "function end: seen = " + seen);

    try {
        g(inner);
        ok(false, "no exception");
    }catch(e) {
        ok(e === 8, "e = " + e);
    }
    ok(inner.keep() === inner, "keep does not return the argument");
    inner.keep = null;
})();

if(Object.defineProperty && Function.prototype.bind && invokeVersion >= 2) (function() {
    var o = {}, r;

    /* a bound function that is replaced while it runs */
    Object.defineProperty(o, "x", {
        get: function(a) {
            Object.defineProperty(o, "x", {value: 1});
            grow(o);
            CollectGarbage();
            return a.v;
        }.bind(o, {v: 7}),
        configurable: true
    });
    r = o.x;
    ok(r === 7, "getter: r = " + r);
    ok(o.x === 1, "getter: o.x = " + o.x);

    r = [];
    Object.defineProperty(o, "y", {
        get: Array.prototype.forEach.bind([1, 2, 3], function(v) {
            r.push(v);
            Object.defineProperty(o, "y", {value: 2, configurable: true});
            CollectGarbage();
        }),
        configurable: true
    });
    o.y;
    ok(r.join() === "1,2,3", "native getter: r = " + r.join());
    ok(o.y === 2, "native getter: o.y = " + o.y);

    r = 0;
    Object.defineProperty(o, "z", {
        set: function(a, v) {
            Object.defineProperty(o, "z", {value: 3});
            CollectGarbage();
            r = a.v + v;
        }.bind(o, {v: 7}),
        configurable: true
    });
    o.z = 1;
    ok(r === 8, "setter: r = " + r);
    ok(o.z === 3, "setter: o.z = " + o.z);
})();

/* the collector: keys that are only in a cycle, and values that only the map has */
if(typeof WeakMap === "function") (function() {
    var map = new WeakMap(), count = 0;

    function released() {
        count++;
    }

    function add(n) {
        var key, value, i;
        for(i = 0; i < n; i++) {
            key = {};
            key.self = key;
            map.set(key, {a: {b: i}, w: watchRelease(released)});
        }
        for(i = 0; i < n; i++) {
            value = {a: {b: i}, w: watchRelease(released)};
            key = {};
            key.self = key;
            map.set(key, value);
        }
    }

    CollectGarbage();
    add(20);
    ok(count === 0, "collector: count before = " + count);
    CollectGarbage();
    ok(count === 40, "collector: count = " + count);
})();

/* "let" is a word of the later version only, so this is compiled where it is known */
if(typeof WeakMap === "function") (function() {
    var saved, r;

    function use(n) {
        var a = n, b = n, c = n;
        return n ? use(n - 1) + a - b + c - c : 0;
    }

    function save(f) {
        saved = f;
    }

    r = (new Function("save",
        "try { { let x = {v: 1}; save(function() { return x; }); throw 2; } } catch(e) { return e; }"))(save);
    ok(r === 2, "block, catch: r = " + r);
    use(20);
    ok(saved().v === 1, "block, catch: v = " + saved().v);

    try {
        (new Function("save",
            "{ let x = {v: 3}; { let y = {v: 4}; save(function() { return x.v + y.v; }); throw 5; } }"))(save);
        ok(false, "no exception");
    }catch(e) {
        ok(e === 5, "block: e = " + e);
    }
    use(20);
    ok(saved() === 7, "block: saved() = " + saved());
})();

reportSuccess();
