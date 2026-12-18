# Networking

Last verified: 2026-10-31

This document describes the network surface imported by `Game.xex`, the
current ReXGlue compatibility behavior, and a safe path toward offline, LAN,
and opt-in community-service support.

Related documents:

- [Architecture](./Architecture.md)
- [File formats](./FileFormats.md)
- [Rendering](./Rendering.md)

## Current status

There is no BFBC2 network service implementation in this repository.

The current runtime is sufficient to initialize parts of the Xbox networking
stack and create host sockets, but Xbox Live identity, secure addressing,
matchmaking, parties, and backend services are incomplete.

A scan of Game's generated registration table found 57 network-adjacent
imports:

- 41 bind to non-stub ReXGlue handlers.
- 16 bind to explicit stubs.
- 0 are missing from the export registry.

"Non-stub" does not mean protocol-complete. Several handlers return fixed,
offline, empty, or failure-shaped compatibility values.

## Layer model

Treat networking as four independent layers:

```text
BFBC2 game/backend protocol
            |
Xbox Live/XAM sessions, identity, parties
            |
XNet secure addressing, keys, QoS, DNS
            |
Winsock-like socket transport
            |
Host OS network stack
```

Progress at a lower layer does not imply that a higher layer is usable.

## Host socket transport

ReXGlue translates many `NetDll_*` socket calls through `XSocket`:

- `socket`
- `closesocket`
- `shutdown`
- `setsockopt`
- `ioctlsocket`
- `bind`
- `connect`
- `listen`
- `accept`
- `select`
- `recv`
- `recvfrom`
- `send`
- `sendto`

Guest socket handles remain Xbox kernel objects while `XSocket` owns the native
host socket. Guest sockaddr fields and error codes are translated at the
boundary.

This provides a usable transport foundation for controlled loopback and LAN
experiments. It does not implement Xbox secure networking or BFBC2 services.

## XNet compatibility state

| Area | Current behavior |
| --- | --- |
| Startup/cleanup | Records startup parameters and returns success |
| Random bytes | Fills the requested buffer with constant `0xBB` bytes |
| Title address | Returns loopback plus a dummy Ethernet address |
| Ethernet link status | Returns zero |
| DNS lookup | Allocates a result carrying an error and signals completion |
| QoS service lookup | Returns an empty result |
| QoS listen | Returns function failed |
| Secure key registration | Stubbed |
| Secure connect/status | Stubbed |
| XNADDR conversion | Partial/failure compatibility behavior |
| System-link port | Placeholder behavior |

The current title address is deliberately local:

```text
127.0.0.1
```

It does not advertise an online address or port.

The constant random-byte implementation is useful for deterministic bring-up
but is not cryptographically secure and must not be used by a real online
identity or key system.

## XAM identity, session, and party state

The runtime exposes local user-profile behavior, but online behavior is mostly
absent:

- Friend lookup reports no friends or not-signed-in behavior.
- Membership/country-by-XUID imports used by Game are stubbed.
- `XamSessionCreateHandle` returns sentinel handle `0xCAFEDEAD`.
- `XamSessionRefObjByHandle` returns sentinel object `0xDEADF00D`.
- Party-list handling returns a code intended to make titles skip party data.
- Party invites, bandwidth, and custom data return failure.
- Most other party operations are explicit stubs.

These values are crash-avoidance shims, not a session model.

## BFBC2 service layer

The game also expects title-specific services above XAM/XNet, including some
combination of:

- Player identity and entitlements.
- Server discovery.
- Matchmaking/session lifecycle.
- Game-server connection metadata.
- Statistics and progression.
- Presence and invites.
- Potential telemetry or service-status requests.

Those endpoints and message formats have not been mapped in this project.
Nothing should silently contact legacy or third-party endpoints during
bring-up.

## Why Windows may show a firewall prompt

Creating or binding a host socket can trigger a host firewall prompt even when
the title never completes online initialization. A prompt is not evidence that
matchmaking or multiplayer works.

The runtime should continue to operate in an offline mode when permission is
denied.

## Target operating modes

### Offline

Default mode.

- No external service connection.
- Local profile only.
- Network-dependent UI receives consistent offline results.
- Single-player startup must not depend on firewall permission.

### Loopback and LAN

Explicit developer/user option.

- Native UDP/TCP transport through `XSocket`.
- Local discovery or explicit address entry.
- No Xbox Live identity requirement.
- Deterministic local identities.
- Suitable for protocol discovery and eventual system-link-style play.

### Community backend

Explicit opt-in only.

- Configurable endpoint.
- Documented protocol adapter.
- No embedded credentials.
- Clear privacy and data-retention policy.
- Authentication and transport security appropriate to the service.
- Clean separation from the low-level socket/XNet compatibility layer.

The runtime should not hard-code an unofficial backend into generic ReXGlue
exports.

## Proposed architecture

```text
Game guest code
      |
      v
Xbox API compatibility
  - XAM user/session/party
  - XNet address/key/QoS
      |
      v
BFBC2 network adapter
  - offline provider
  - LAN provider
  - optional service provider
      |
      v
Transport
  - host UDP/TCP sockets
  - DNS
  - timers/events/overlapped I/O
```

Provider selection should be a startup setting. The offline provider must
remain fully functional when no network permission is available.

## Bring-up plan

### Phase 0: offline correctness

- Trace which network imports run during Game initialization.
- Replace accidental success-shaped placeholders with intentional offline
  status codes.
- Confirm denial of firewall permission does not block single-player.
- Add bounded logging without recording sensitive payloads.

### Phase 1: transport tests

- Unit-test sockaddr and byte-order conversion.
- Test UDP and TCP loopback.
- Test nonblocking sockets and `select`.
- Implement and test `getsockname`, `getpeername`, and required options.
- Correct host-to-Xbox error translation.

### Phase 2: title address and DNS

- Provide a stable local identity.
- Implement asynchronous host DNS behind the existing event/result ABI.
- Make link status reflect the selected operating mode.
- Remove dummy string/address values.

### Phase 3: LAN discovery

- Identify BFBC2 discovery and join packet flows from local captures.
- Keep packet parsing bounds-checked and versioned.
- Support explicit IP connection before broadcast discovery.
- Avoid depending on unavailable Xbox secure-address services.

### Phase 4: sessions and parties

- Replace sentinel session handles with real kernel objects.
- Model local session creation, reference counting, and teardown.
- Add only the party operations BFBC2 demonstrably requires.
- Keep online-service state out of generic socket code.

### Phase 5: optional service adapter

- Document requests and responses.
- Add authentication only after the service contract is known.
- Make endpoints and trust roots configurable.
- Provide a clear disable/delete-data path.

## Diagnostics

Recommended tracing fields:

- Guest import name and return status.
- Socket handle and operation, without payload by default.
- Address family, protocol, and byte counts.
- Async event completion and timing.
- Selected provider/mode.
- Session-object lifecycle.

Do not log:

- Passwords or service tokens.
- Private keys.
- Full user identifiers unless explicitly requested for a local debug build.
- Packet payloads by default.

Payload capture should be an explicit developer option, stored locally, and
documented as potentially sensitive.

## Security and reliability requirements

- Validate every guest pointer and buffer length.
- Cap packet and allocation sizes.
- Use cryptographically secure host randomness for any real key material.
- Do not reuse the deterministic `0xBB` compatibility output for security.
- Rate-limit discovery and service requests.
- Bind only to requested interfaces.
- Require user opt-in before contacting external services.
- Keep secrets outside source, config examples, and logs.
- Do not bypass third-party authentication, authorization, bans, or service
  access controls.
- Fuzz packet and DB/service-response parsers before exposing a public listener.

## Completion criteria

Offline support is complete when:

- Game reaches single-player without network permission.
- Network-dependent UI fails gracefully and consistently.
- No external endpoints are contacted.

LAN support is complete when:

- Two local instances can discover or explicitly connect.
- Session teardown releases every socket and guest object.
- Reconnect and timeout behavior are deterministic.

An online provider is complete only when:

- Its endpoint, identity, security, privacy, and failure contracts are
  documented.
- It is opt-in and separable from the core runtime.
- Integration tests cover unavailable, slow, invalid, and malicious responses.
