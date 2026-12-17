// SPDX-License-Identifier: GPL-3.0-or-later
// Only the real HTTP surface is compiled. Native signer, assets and transport
// modules are absent; entering the signer is a counted synthetic error.
#![allow(dead_code)]

pub type Result<T> = std::result::Result<T, anyhow::Error>;

pub mod signer {
    use std::cell::Cell;

    thread_local! { pub static ENTRIES: Cell<u32> = const { Cell::new(0) }; }

    pub struct Config { pub version: u32 }
    impl Config {
        pub fn oneios() -> Self { Self { version: 200 } }
    }

    pub struct Signer;
    impl Signer {
        pub fn new(_: &Config, _: Option<std::path::PathBuf>) -> crate::Result<Self> {
            ENTRIES.with(|entries| entries.set(entries.get() + 1));
            Err(anyhow::anyhow!("synthetic signer deliberately unavailable"))
        }
        pub fn sign(&mut self, _: &[u8]) -> crate::Result<Vec<u8>> {
            panic!("native signing is not linked in the HTTP fixture")
        }
    }
}

#[path = "upstream/tools/sapd/src/service.rs"]
mod service;
