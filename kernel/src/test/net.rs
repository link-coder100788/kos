//! std::net over the network task. Only what QEMU's user-mode network
//! answers by itself, so `make test` doesn't need the internet.
//!
//! `make test` forwards this computer's port HOST_PORT to KOS's
//! LISTEN_PORT, so connecting to 10.0.2.2:HOST_PORT (this computer, as
//! QEMU shows it to KOS) comes back in to a listener here.

use core::time::Duration;
use crate::arch::timer::uptime_ms;
use crate::scheduler::wait::sleep_ms;
use crate::std::io::{ErrorKind, Read, Write};
use crate::std::net::{SocketAddr, SocketAddrV4, Ipv4Addr, TcpListener, TcpStream, ToSocketAddrs, UdpSocket, UDP_MAX_DATAGRAM};

/// The Makefile's TEST_PORT and TEST_HOST_PORT.
const LISTEN_PORT: u16 = 7321;
const HOST_PORT: u16 = 47321;

fn addr(a: [u8; 4], port: u16) -> SocketAddr {
    SocketAddr::V4(SocketAddrV4::new(Ipv4Addr::from(a), port))
}

fn test_addresses_parse() {
    let mut it = "10.0.2.2:80".to_socket_addrs().unwrap();
    assert_eq!(it.next(), Some(addr([10, 0, 2, 2], 80)));
    assert_eq!(("1.2.3.4", 5).to_socket_addrs().unwrap().next(), Some(addr([1, 2, 3, 4], 5)));
    assert_eq!("no port".to_socket_addrs().unwrap_err().kind(), ErrorKind::InvalidInput);
}

fn test_udp_bind_picks_a_port() {
    let socket = UdpSocket::bind("0.0.0.0:0").unwrap();
    let SocketAddr::V4(local) = socket.local_addr().unwrap() else { panic!() };
    assert_ne!(local.port(), 0);
    assert_eq!(*local.ip(), Ipv4Addr::new(10, 0, 2, 15));
}

fn test_udp_port_in_use() {
    let first = UdpSocket::bind("0.0.0.0:7001").unwrap();
    assert_eq!(UdpSocket::bind("0.0.0.0:7001").err().unwrap().kind(), ErrorKind::AddrInUse);
    drop(first);
    // Closing gives the port back (once the network task has seen it).
    sleep_ms(100);
    UdpSocket::bind("0.0.0.0:7001").unwrap();
}

fn test_udp_dhcp_port_refused() {
    assert_eq!(UdpSocket::bind("0.0.0.0:68").err().unwrap().kind(), ErrorKind::InvalidInput);
}

fn test_udp_read_timeout_and_nonblocking() {
    let socket = UdpSocket::bind("0.0.0.0:0").unwrap();
    let mut buf = [0u8; 16];
    socket.set_read_timeout(Some(Duration::from_millis(100))).unwrap();
    let start = uptime_ms();
    assert_eq!(socket.recv_from(&mut buf).unwrap_err().kind(), ErrorKind::TimedOut);
    assert!(uptime_ms() - start >= 90);
    socket.set_nonblocking(true).unwrap();
    assert_eq!(socket.recv_from(&mut buf).unwrap_err().kind(), ErrorKind::WouldBlock);
}

fn test_udp_send_errors() {
    let socket = UdpSocket::bind("0.0.0.0:0").unwrap();
    let big = [0u8; UDP_MAX_DATAGRAM + 1];
    assert_eq!(socket.send_to(&big, "10.0.2.2:9").unwrap_err().kind(), ErrorKind::InvalidInput);
    assert_eq!(socket.send(b"x").unwrap_err().kind(), ErrorKind::NotConnected);
    assert_eq!(socket.send_to(b"x", "10.0.2.2:9").unwrap(), 1);
    socket.connect("10.0.2.2:9").unwrap();
    assert_eq!(socket.peer_addr().unwrap(), addr([10, 0, 2, 2], 9));
    assert_eq!(socket.send(b"xy").unwrap(), 2);
}

fn test_tcp_refused() {
    // QEMU passes the connection on to this computer's port 1, where
    // nothing listens.
    assert!(TcpStream::connect("10.0.2.2:1").is_err());
}

fn test_tcp_listen_ports() {
    let any = TcpListener::bind("0.0.0.0:0").unwrap();
    let SocketAddr::V4(local) = any.local_addr().unwrap() else { panic!() };
    assert_ne!(local.port(), 0);
    let first = TcpListener::bind("0.0.0.0:7002").unwrap();
    assert_eq!(TcpListener::bind("0.0.0.0:7002").err().unwrap().kind(), ErrorKind::AddrInUse);
    drop(first);
    sleep_ms(100);
    TcpListener::bind("0.0.0.0:7002").unwrap();
}

fn test_tcp_accept_nonblocking_and_timeout() {
    let listener = TcpListener::bind("0.0.0.0:0").unwrap();
    listener.set_nonblocking(true).unwrap();
    assert_eq!(listener.accept().err().unwrap().kind(), ErrorKind::WouldBlock);
    listener.set_nonblocking(false).unwrap();
    listener.set_accept_timeout(Some(Duration::from_millis(100))).unwrap();
    assert_eq!(listener.accept().err().unwrap().kind(), ErrorKind::TimedOut);
}

fn test_tcp_accept_round_trip() {
    let listener = TcpListener::bind(("0.0.0.0", LISTEN_PORT)).unwrap();
    listener.set_accept_timeout(Some(Duration::from_secs(5))).unwrap();
    // Two clients at once, each to its own accepted connection.
    let mut clients = [
        TcpStream::connect(("10.0.2.2", HOST_PORT)).unwrap(),
        TcpStream::connect(("10.0.2.2", HOST_PORT)).unwrap(),
    ];
    let mut servers = [listener.accept().unwrap().0, listener.accept().unwrap().0];
    for (i, (client, server)) in clients.iter_mut().zip(servers.iter_mut()).enumerate() {
        client.set_read_timeout(Some(Duration::from_secs(5))).unwrap();
        server.set_read_timeout(Some(Duration::from_secs(5))).unwrap();
        // QEMU makes the connection, so it comes from this computer.
        let SocketAddr::V4(peer) = server.peer_addr().unwrap() else { panic!() };
        assert_eq!(*peer.ip(), Ipv4Addr::new(10, 0, 2, 2));
        assert_eq!(server.local_addr().unwrap().port(), LISTEN_PORT);
        let ping = [b'p', b'0' + i as u8];
        client.write_all(&ping).unwrap();
        let mut got = [0u8; 2];
        server.read_exact(&mut got).unwrap();
        assert_eq!(got, ping);
        server.write_all(b"pong").unwrap();
        let mut got = [0u8; 4];
        client.read_exact(&mut got).unwrap();
        assert_eq!(&got, b"pong");
    }
    // Closing the server's end ends the client's reads.
    drop(servers);
    let mut rest = alloc::vec::Vec::new();
    clients[0].read_to_end(&mut rest).unwrap();
    assert!(rest.is_empty());
}

/// TCP to this computer itself: 127.0.0.1, "localhost" and the address
/// DHCP gave it all go through the loopback interface, never the device.
fn test_tcp_loopback() {
    let listener = TcpListener::bind("0.0.0.0:0").unwrap();
    listener.set_accept_timeout(Some(Duration::from_secs(5))).unwrap();
    let port = listener.local_addr().unwrap().port();
    for (host, from) in [("127.0.0.1", [127, 0, 0, 1]), ("localhost", [127, 0, 0, 1]), ("10.0.2.15", [10, 0, 2, 15])] {
        let mut client = TcpStream::connect((host, port)).unwrap();
        let (mut server, peer) = listener.accept().unwrap();
        let SocketAddr::V4(peer) = peer else { panic!() };
        assert_eq!(peer.ip().octets(), from, "{} connected from {}", host, peer);
        client.set_read_timeout(Some(Duration::from_secs(5))).unwrap();
        server.set_read_timeout(Some(Duration::from_secs(5))).unwrap();
        // More than one window's worth each way.
        let data: alloc::vec::Vec<u8> = (0..200_000u32).map(|i| (i % 251) as u8).collect();
        client.write_all(&data).unwrap();
        let mut got = alloc::vec![0u8; data.len()];
        server.read_exact(&mut got).unwrap();
        assert!(got == data, "{}: bytes changed on the way", host);
        server.write_all(b"pong").unwrap();
        drop(server);
        let mut rest = alloc::vec::Vec::new();
        client.read_to_end(&mut rest).unwrap();
        assert_eq!(&rest, b"pong");
    }
    // Nothing listening: refused at once (a reset), not timed out.
    let start = uptime_ms();
    assert!(TcpStream::connect("127.0.0.1:1").is_err());
    assert!(uptime_ms() - start < 2_000);
}

fn test_udp_loopback() {
    let a = UdpSocket::bind("0.0.0.0:0").unwrap();
    let b = UdpSocket::bind("0.0.0.0:0").unwrap();
    b.set_read_timeout(Some(Duration::from_secs(5))).unwrap();
    a.set_read_timeout(Some(Duration::from_secs(5))).unwrap();
    let a_port = a.local_addr().unwrap().port();
    let b_port = b.local_addr().unwrap().port();
    a.send_to(b"hello", ("127.0.0.1", b_port)).unwrap();
    let mut buf = [0u8; 16];
    let (n, from) = b.recv_from(&mut buf).unwrap();
    assert_eq!((&buf[..n], from), (&b"hello"[..], addr([127, 0, 0, 1], a_port)));
    b.send_to(b"back", from).unwrap();
    let (n, _) = a.recv_from(&mut buf).unwrap();
    assert_eq!(&buf[..n], b"back");
}

// sendto's path: a socket descriptor, unbound or bound to any port, sends
// to the port it's given, not its own.
fn test_udp_sendto_descriptor() {
    let b = UdpSocket::bind("0.0.0.0:0").unwrap();
    b.set_read_timeout(Some(Duration::from_secs(5))).unwrap();
    let b_port = b.local_addr().unwrap().port();
    let unbound = crate::fd::socket(false);
    unbound.send_datagram("127.0.0.1", b_port, b"first").unwrap();
    let bound = crate::fd::socket(false);
    if let crate::fd::Object::Socket(s) = &*bound {
        // As bind(0) leaves it: open, with port 0 remembered.
        *s.lock() = crate::fd::Socket::Udp { sock: Some(crate::net::sock_open(0, None).unwrap()), port: 0, peer: None };
    }
    bound.send_datagram("127.0.0.1", b_port, b"second").unwrap();
    let mut buf = [0u8; 16];
    for want in [&b"first"[..], b"second"] {
        let (n, _) = b.recv_from(&mut buf).unwrap();
        assert_eq!(&buf[..n], want);
    }
}

fn test_ping_loopback() {
    let pending = crate::net::ping("127.0.0.1");
    let start = uptime_ms();
    let result = loop {
        if let Some(r) = pending.poll() {
            break r;
        }
        assert!(uptime_ms() - start < 5_000, "no reply from 127.0.0.1");
        sleep_ms(10);
    };
    assert!(result.is_ok(), "ping 127.0.0.1: {:?}", result);
}

fn test_resolv_conf() {
    use crate::filesys::fs_ipc::{fs_call_as, FsRequest, FsResponse};
    let want = alloc::format!("nameserver {}\n", crate::net::status().dns.first().expect("DHCP gave no DNS server"));
    let start = uptime_ms();
    loop {
        let text = match fs_call_as(crate::users::ROOT, FsRequest::Read { cwd: "/".into(), path: crate::net::RESOLV_FILE.into() }) {
            FsResponse::Data(bytes) => alloc::string::String::from_utf8_lossy(&bytes).into_owned(),
            _ => alloc::string::String::new(),
        };
        if text.contains(&want) {
            break;
        }
        assert!(uptime_ms() - start < 5_000, "{} never said {:?}; it has {:?}", crate::net::RESOLV_FILE, want, text);
        sleep_ms(20);
    }
}

pub fn run() {
    // Sockets need an address from DHCP.
    let start = uptime_ms();
    while crate::net::status().address.is_none() {
        assert!(uptime_ms() - start < 15_000, "no address from DHCP");
        sleep_ms(50);
    }
    crate::test::run_all(&[
        &test_addresses_parse,
        &test_udp_bind_picks_a_port,
        &test_udp_port_in_use,
        &test_udp_dhcp_port_refused,
        &test_udp_read_timeout_and_nonblocking,
        &test_udp_send_errors,
        &test_tcp_refused,
        &test_tcp_listen_ports,
        &test_tcp_accept_nonblocking_and_timeout,
        &test_tcp_accept_round_trip,
        &test_tcp_loopback,
        &test_udp_loopback,
        &test_udp_sendto_descriptor,
        &test_ping_loopback,
        &test_resolv_conf,
    ]);
}
