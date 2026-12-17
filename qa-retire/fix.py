# SPDX-License-Identifier: GPL-3.0-or-later
"""One exact source change after the Actions-only old-behavior reproduction."""
from pathlib import Path

p = Path('crates/metal2vulkan-runtime/src/memory.rs')
s = p.read_text()
old = '            Rule::Free(memory, cause) => {\n'
assert s.count(old) == 1
s = s.replace(old, '            Rule::Free(memory, _) => {\n')
old = '                gone = state.take_out(class, memory).map(|allocation| {\n'
assert s.count(old) == 1
s = s.replace(old, '''                // Another take can change the reserve or bring idle long bytes below the bound
                // while the lock is dropped. Free only what the same rule still selects now.
                let Rule::Free(current, cause) = pool.rule(&state, class, pass) else {
                    continue;
                };
                if current != memory {
                    continue;
                }
''' + old)
p.write_bytes(s.encode())
