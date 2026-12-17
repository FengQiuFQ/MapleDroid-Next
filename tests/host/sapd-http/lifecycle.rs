// SPDX-License-Identifier: GPL-3.0-or-later
// Each scenario gets a fresh process and the real service::Service::serve().
// No native signer, Apple assets, remote network, or successful signature exists.
use sapd_http_contract::{service::Service, signer};
use std::io::{Read, Write};
use std::net::{Shutdown, TcpStream};
use std::sync::atomic::Ordering::SeqCst;
use std::time::{Duration, Instant};

fn exchange(request: &[u8]) -> String {
    let mut socket = TcpStream::connect("127.0.0.1:8099").unwrap();
    socket.set_read_timeout(Some(Duration::from_secs(2))).unwrap();
    socket.write_all(request).unwrap();
    socket.shutdown(Shutdown::Write).unwrap();
    let mut response = String::new();
    socket.read_to_string(&mut response).unwrap();
    response
}

fn starts() -> u32 { signer::STARTS.load(SeqCst) }
fn sign() -> String { exchange(b"POST /sign HTTP/1.1\r\nContent-Length: 3\r\n\r\nabc") }
fn ready() -> String { exchange(b"GET /readyz HTTP/1.1\r\n\r\n") }
fn health() -> String { exchange(b"GET /healthz HTTP/1.1\r\n\r\n") }

fn main() {
    let case = std::env::args().nth(1).expect("lifecycle scenario");
    std::thread::spawn(|| Service::new(signer::Config::oneios(), None).serve().unwrap());
    let deadline = Instant::now() + Duration::from_secs(2);
    while TcpStream::connect("127.0.0.1:8099").is_err() {
        assert!(Instant::now() < deadline, "listener did not start");
        std::thread::sleep(Duration::from_millis(1));
    }
    match case.as_str() {
        "idle" => {
            assert!(health().starts_with("HTTP/1.1 200 "));
            assert!(ready().starts_with("HTTP/1.1 503 "));
            // The pinned source retries in the background after three seconds.
            std::thread::sleep(Duration::from_millis(3200));
            assert_eq!(starts(), 0, "idle service entered the signer");
            assert!(ready().starts_with("HTTP/1.1 503 "));
        }
        "original-missing-assets" => {
            // The listener can become reachable before the old warm-up thread runs.
            // Wait for unsolicited entry before asserting the original-source defect;
            // patched missing-assets keeps its immediate zero-count checks below.
            let deadline = Instant::now() + Duration::from_secs(2);
            while starts() == 0 {
                assert!(Instant::now() < deadline, "original source did not enter the signer while idle");
                std::thread::sleep(Duration::from_millis(1));
            }
            assert_eq!(starts(), 0, "signer entered before POST /sign");
        }
        "missing-assets" => {
            // No request can be silently replaced by an eager initialisation.
            assert_eq!(starts(), 0, "signer entered before POST /sign");
            for expected in [1, 2] {
                let response = sign();
                assert!(response.starts_with("HTTP/1.1 503 "), "{response}");
                assert!(response.ends_with("synthetic signer deliberately unavailable"));
                assert_eq!(starts(), expected, "failed initialisation retried autonomously");
                assert!(ready().starts_with("HTTP/1.1 503 "));
                assert!(health().starts_with("HTTP/1.1 200 "));
                std::thread::sleep(Duration::from_millis(3200));
                assert_eq!(starts(), expected, "failure scheduled a background retry");
            }
        }
        "initializing-health" => {
            assert_eq!(starts(), 0, "signer entered before POST /sign");
            signer::HOLD_INIT.store(true, SeqCst);
            let request = std::thread::spawn(sign);
            let deadline = Instant::now() + Duration::from_secs(1);
            while starts() == 0 {
                assert!(Instant::now() < deadline, "request did not reach initialisation");
                std::thread::sleep(Duration::from_millis(1));
            }
            assert!(health().starts_with("HTTP/1.1 200 "));
            assert!(ready().starts_with("HTTP/1.1 503 "));
            assert_eq!(starts(), 1);
            signer::HOLD_INIT.store(false, SeqCst);
            assert!(request.join().unwrap().starts_with("HTTP/1.1 503 "));
            assert_eq!(starts(), 1);
        }
        "sign-error" => {
            assert_eq!(starts(), 0, "signer entered before POST /sign");
            signer::ALLOW_INIT.store(true, SeqCst);
            let response = sign();
            assert!(response.starts_with("HTTP/1.1 500 "), "{response}");
            assert!(response.ends_with("synthetic signing failure"));
            assert_eq!(starts(), 2, "existing bounded one-rebuild policy changed");
        }
        _ => panic!("unknown lifecycle scenario"),
    }
    println!("PASS {case}: signer initialisations={}", starts());
}
