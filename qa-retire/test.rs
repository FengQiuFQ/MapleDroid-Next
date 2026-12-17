// SPDX-License-Identifier: GPL-2.0-or-later OR LGPL-3.0-or-later
#[cfg(all(test, any(m2v_gpu, m2v_cpu_icd)))]
mod retirement_recheck {
    use super::*;
    use crate::tests::command::on_device::{within, PATIENCE};
    use crate::tests::devices_of_the_cfgs_kind;
    use crate::{Device, DeviceOptions, Gauges};
    use std::sync::{mpsc, Barrier};
    use std::thread;

    struct Unpark<'a>(&'a Barrier);

    impl Drop for Unpark<'_> {
        fn drop(&mut self) {
            self.0.wait();
        }
    }

    fn exercise(quiet: bool, changed: bool) {
        let instance = crate::Instance::new(&[]).expect("an unvalidated test instance");
        let devices = devices_of_the_cfgs_kind(&instance);
        assert!(!devices.is_empty(), "no device of this cfg's kind");
        for (name, physical) in &devices {
            let park = Arc::new(Barrier::new(2));
            let device = Device::new(
                physical,
                DeviceOptions {
                    maker: MakerTest::Park(Arc::clone(&park)),
                    ..DeviceOptions::default()
                },
            )
            .expect("a device with its maker parked");
            park.wait();
            let unpark = Unpark(&park);
            let core = device.core();
            let pool = &core.pool;
            let counters = device.counters();
            let clock = pool.hold_idle_clock();
            // Hold Shared live so a quiet pass weighs only the Private class.
            let shared = pool
                .take(core, MemoryClass::Shared, ALLOCATION_LEN, u64::MAX, Site::SharedTake)
                .expect("a live Shared reserve");
            let take = |len| {
                pool.take(core, MemoryClass::Private, len, u64::MAX, Site::TextureBlock)
                    .expect("a whole Private texture block")
            };
            let len = if quiet { ALLOCATION_LEN } else { 24_248_320 };
            let target = take(len);
            let original = target.allocation;
            pool.give_back(target);
            // These are made while live, not one repeatedly reused allocation.
            let others: Vec<_> = (0..if quiet { 1 } else { 8 })
                .map(|_| take(2 * ALLOCATION_LEN))
                .collect();
            for memory in others {
                pool.give_back(memory);
            }
            let resident = counters.gauges().private_allocation_bytes;
            let pass = if quiet { Pass::Quiet } else { Pass::At(pool.stamp()) };
            assert!(matches!(
                pool.rule(&pool.lock(), MemoryClass::Private, pass),
                Rule::Free(memory, _) if memory == target.memory
            ));
            let (freed, live) = thread::scope(|scope| {
                let (arrived, at_gate) = mpsc::channel();
                let (go, gate) = mpsc::channel();
                pool.gate_window((arrived, gate));
                let step = scope.spawn(|| {
                    let (state, step) = idle_step(core, pool.lock(), pass, &mut false);
                    drop(state);
                    matches!(step, Idle::Freed)
                });
                at_gate.recv_timeout(PATIENCE).expect("the retirement wait window");
                let live = changed.then(|| take(2 * ALLOCATION_LEN));
                let state = pool.lock();
                assert!(state.allocations[MemoryClass::Private.index()]
                    .iter()
                    .any(|allocation| allocation.id == original && allocation.live == 0));
                assert_eq!(
                    matches!(pool.rule(&state, MemoryClass::Private, pass), Rule::Free(_, _)),
                    !changed
                );
                if !quiet && changed {
                    assert!(state.over_bound(MemoryClass::Private).is_none());
                }
                drop(state);
                drop(go);
                (step.join().expect("the retirement step"), live)
            });
            let idle_before = counters.gauges().private_idle_bytes;
            let resident_after_step = counters.gauges().private_allocation_bytes;
            let before = counters.metrics();
            let again = take(len);
            let after = counters.metrics();
            let makes = after.texture_block_allocations.count - before.texture_block_allocations.count;
            let hits = after.takes_from_free_ranges - before.takes_from_free_ranges;
            let same = again.allocation == original;
            let after_resident = counters.gauges().private_allocation_bytes;
            println!(
                "retirement recheck: {name}: {len}: changed={changed} freed={freed} same={same} driver_calls={makes} \
                 reuse_hits={hits} idle_before={idle_before} resident_before={resident} \
                 resident_after_step={resident_after_step} \
                 resident_after={after_resident}"
            );
            pool.give_back(again);
            if let Some(live) = live {
                pool.give_back(live);
            }
            pool.give_back(shared);
            // The same pressure/quiet rules still drain the allocations once nobody holds them.
            for _ in 0..32 {
                let (state, step) = idle_step(core, pool.lock(), Pass::Quiet, &mut false);
                drop(state);
                if !matches!(step, Idle::Freed) {
                    break;
                }
            }
            assert_eq!(counters.gauges().private_allocation_bytes, 0);
            pool.stop();
            drop(clock);
            drop(unpark);
            drop(device);
            within("all gauges zero after the retirement test", || {
                counters.gauges() == Gauges::default()
            });
            assert_eq!(freed, !changed, "retirement must use the current rule");
            assert_eq!(same, changed, "reuse must match the current retirement rule");
            assert_eq!(
                (makes, hits),
                if changed { (0, 1) } else { (1, 0) },
                "driver makes and reuse hits must remain distinct"
            );
            assert_eq!(after_resident, resident, "no additional allocation resident");
        }
    }

    #[test]
    fn an_over_bound_free_rechecks_the_idle_bytes_after_its_wait() {
        exercise(false, true);
    }

    #[test]
    fn a_quiet_free_rechecks_the_unit_reserve_after_its_wait() {
        exercise(true, true);
    }

    #[test]
    fn a_still_over_bound_allocation_is_freed_and_the_next_take_makes() {
        exercise(false, false);
    }

    #[test]
    fn a_still_quiet_unit_is_freed_and_the_next_take_makes() {
        exercise(true, false);
    }
}
