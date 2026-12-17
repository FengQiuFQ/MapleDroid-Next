# SPDX-License-Identifier: GPL-3.0-or-later
"""Apply the inline-recovery correction after the product recheck."""
from pathlib import Path


p = Path('crates/metal2vulkan-runtime/src/memory.rs')
s = p.read_text()
old = """enum Idle {
    /// It freed one thing: a preprocess region, a parameter ring block, an idle allocation or a
    /// staging region.
    Freed,
    /// It freed nothing: the next is due at this wake, or nothing it weighs is idle (no part).
    Wake(Wake),
}"""
assert s.count(old) == 1
s = s.replace(old, """enum Idle {
    /// It freed one thing: a preprocess region, a parameter ring block, an idle allocation or a
    /// staging region.
    Freed,
    /// The allocation selected before its wait was checked is no longer the current rule.
    /// Re-run the pass so inline pressure recovery can check the new selection before retrying.
    Recheck,
    /// It freed nothing: the next is due at this wake, or nothing it weighs is idle (no part).
    Wake(Wake),
}""")
old = """                let Rule::Free(current, cause) = pool.rule(&state, class, pass) else {
                    continue;
                };
                if current != memory {
                    continue;
                }
"""
assert s.count(old) == 1
s = s.replace(old, """                let Rule::Free(current, cause) = pool.rule(&state, class, pass) else {
                    return (state, Idle::Recheck);
                };
                if current != memory {
                    return (state, Idle::Recheck);
                }
""")
old = """        let mut wake = match step {
            Idle::Freed => continue,
            Idle::Wake(wake) => wake,
        };
"""
assert s.count(old) == 1
s = s.replace(old, """        let mut wake = match step {
            Idle::Freed | Idle::Recheck => continue,
            Idle::Wake(wake) => wake,
        };
""")
old = """        if let Idle::Wake(_) = step {
            return;
        }
"""
assert s.count(old) == 1
s = s.replace(old, """        match step {
            Idle::Freed | Idle::Recheck => continue,
            Idle::Wake(_) => return,
        }
""")
p.write_text(s, encoding='utf8', newline='\n')
