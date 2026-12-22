# MFJ-998 station program - design note

**Status:** a test on a fork. Not part of PR #8023 or RFC #8030, which cover the
serial peripheral only. It would need an RFC of its own.

## Why a program at the station

The tuner sleeps between overs. A frame has to reach it 30-80 ms after its wake
byte, and replies are timed too
([design note, section 3](architecture/mfj998-tuner-design.md)). ser2net and
similar adapters, which the ACOM, SPE and KPA500 rows use, put the network
inside that window. So the serial engine (`Mfj998Connection`, unchanged) runs at
the station, and only requests and snapshots cross the network.

```
MFJ-998 -- serial -- mfj998-station -- TCP -- Mfj998StationClient -- Mfj998Link -- MFJ applet
                     (Mfj998Connection)
```

`Mfj998Link` has the same interface for both, so the applet and the wiring do
not know which one is in use.

## The link

TCP, port 9980, one JSON object a line (`src/core/Mfj998Station.h`).

| From | Message | Content |
|---|---|---|
| station | `hello` | protocol version, a random number |
| client | `auth` | its random number, proof |
| station | `welcome` / `denied` | the station's own proof / the reason |
| station | `tick`, every 500 ms | its clock, whether this client operates |
| client | `state`, on every tick and change | that clock (`echo`), radio known, transmitting, TUNE carrier |
| client | `options` | allow TUNE, allow control writes, reads |
| client | `do` | `echo`, one request |
| station | `status` | the engine's snapshot, at most ten a second |
| station | `refused` | the reason |

- **Access code:** made by the station, 16 random characters. It is never sent:
  each side sends an HMAC-SHA256 of both random numbers. AetherSDR keeps the
  code in the OS credential store (`PeripheralAuthStore`), once accepted.
- **Not encrypted.** The station listens on one chosen address: loopback, a
  private network, or a VPN (100.64.0.0/10). It refuses "every address" and
  public ones.

## Safety

- **The radio's state comes first.** The engine starts "not transmitting", which
  is right on the operator's own computer and wrong for a remote one. The
  station therefore tells it "transmitting" whenever it has no operator, the
  operator's AetherSDR has no radio, or the last state is over 1.5 s old.
- **Age without a shared clock.** Every state and request carries the station's
  own last clock value. A request older than 1.5 s is refused (`late`), so a
  press held up in a stalled network is not carried out when it clears.
- **A hung AetherSDR counts as absent.** The client answers from the main thread,
  the one that knows the radio's state.
- **Nothing is held or repeated.** A request with the link down or slow is refused
  in AetherSDR.
- **The engine's own rules are unchanged** and apply at the station, on the
  tuner's own readings.
- **One operator.** The longest-connected client operates and the rest watch. A
  transmission reported by any of them counts.

**A limit:** the radio's state reaches the station one network delay late. If the
operator keys just after a receive-only request, the relays may move at the start
of the transmission. The tuner's own RF report is the only guard in that moment.

## Tests

- `mfj998_station_wire_test`: message format and proofs, no socket.
- `tools/mfj998/station_harness.cpp`, by hand: the real station program with the
  mock tuner on a pty, through a relay that can stall.

Not tested: a real tuner, and Windows beyond starting the program in CI.
