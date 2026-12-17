// SPDX-License-Identifier: GPL-3.0-or-later
// Only the real HTTP surface is compiled. Native signer, assets and transport
// modules are absent; entering the signer is a counted synthetic error.
#![allow(dead_code)]

pub type Result<T> = std::result::Result<T, anyhow::Error>;

pub mod signer {
    use std::cell::Cell;
    use std::sync::atomic::{AtomicBool, AtomicU32, Ordering};

    thread_local! { pub static ENTRIES: Cell<u32> = const { Cell::new(0) }; }

    pub static STARTS: AtomicU32 = AtomicU32::new(0);
    pub static HOLD_INIT: AtomicBool = AtomicBool::new(false);
    pub static ALLOW_INIT: AtomicBool = AtomicBool::new(false);

    pub struct Config { pub version: u32 }
    impl Config {
        pub fn oneios() -> Self { Self { version: 200 } }
    }

    pub struct Signer;
    impl Signer {
        pub fn new(_: &Config, _: Option<std::path::PathBuf>) -> crate::Result<Self> {
            ENTRIES.with(|entries| entries.set(entries.get() + 1));
            STARTS.fetch_add(1, Ordering::SeqCst);
            while HOLD_INIT.load(Ordering::SeqCst) {
                std::thread::sleep(std::time::Duration::from_millis(1));
            }
            if ALLOW_INIT.load(Ordering::SeqCst) { return Ok(Self); }
            Err(anyhow::anyhow!("synthetic signer deliberately unavailable"))
        }
        pub fn sign(&mut self, _: &[u8]) -> crate::Result<Vec<u8>> {
            Err(anyhow::anyhow!("synthetic signing failure"))
        }
    }
}

#[path = "upstream/tools/sapd/src/service.rs"]
pub mod service;
