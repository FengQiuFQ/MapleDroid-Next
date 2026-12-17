// SPDX-License-Identifier: GPL-3.0-or-later
// Compiled as a child of the actual service module; no replacement HTTP parser.
use super::*;
use std::net::Shutdown;

fn exchange(parts: &[&[u8]]) -> (String, u32) {
    let listener = TcpListener::bind("127.0.0.1:0").unwrap();
    let mut client = TcpStream::connect(listener.local_addr().unwrap()).unwrap();
    client.set_read_timeout(Some(Duration::from_secs(3))).unwrap();
    let worker = std::thread::spawn(move || {
        let (stream, _) = listener.accept().unwrap();
        let service = Service::new(Config::oneios(), None);
        service.handle(stream).unwrap();
        crate::signer::ENTRIES.with(|entries| entries.get())
    });
    for part in parts {
        client.write_all(part).unwrap();
    }
    client.shutdown(Shutdown::Write).unwrap();
    let mut reply = String::new();
    client.read_to_string(&mut reply).unwrap();
    (reply, worker.join().unwrap())
}

#[test]
fn truncated_sign_body_never_enters_signer() {
    let (reply, entered) = exchange(&[b"POST /sign HTTP/1.1\r\nContent-Length: 3\r\n\r\nab"]);
    assert!(reply.starts_with("HTTP/1.1 400 Bad Request\r\n"), "{reply}");
    assert_eq!(entered, 0);
}

#[test]
fn missing_sign_body_never_enters_signer() {
    let (reply, entered) = exchange(&[b"POST /sign HTTP/1.1\r\nContent-Length: 3\r\n\r\n"]);
    assert!(reply.starts_with("HTTP/1.1 400 Bad Request\r\n"), "{reply}");
    assert_eq!(entered, 0);
}

#[test]
fn complete_body_keeps_the_existing_handler_error() {
    let (reply, entered) = exchange(&[
        b"POST /sign HTTP/1.1\r\nContent-Length: 3\r\n\r\n", b"a", b"bc"]);
    assert!(reply.starts_with("HTTP/1.1 503 Service Unavailable\r\n"), "{reply}");
    assert_eq!(entered, 1);
}

#[test]
fn zero_length_body_keeps_the_existing_handler_error() {
    let (reply, entered) = exchange(&[b"POST /sign HTTP/1.1\r\nContent-Length: 0\r\n\r\n"]);
    assert!(reply.starts_with("HTTP/1.1 503 Service Unavailable\r\n"), "{reply}");
    assert_eq!(entered, 1);
}

#[test]
fn oversized_body_keeps_the_existing_limit() {
    let (reply, entered) = exchange(&[b"POST /sign HTTP/1.1\r\nContent-Length: 1048577\r\n\r\n"]);
    assert!(reply.starts_with("HTTP/1.1 413 Payload Too Large\r\n"), "{reply}");
    assert_eq!(entered, 0);
}

#[test]
fn health_stays_independent_of_signer() {
    let (reply, entered) = exchange(&[b"GET /healthz HTTP/1.1\r\n\r\n"]);
    assert!(reply.starts_with("HTTP/1.1 200 OK\r\n"), "{reply}");
    assert!(reply.ends_with("ok\n"));
    assert_eq!(entered, 0);
}
