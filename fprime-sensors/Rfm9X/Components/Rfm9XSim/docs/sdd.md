# Rfm9X::Rfm9XSim

`Rfm9XSim` is a passive test component that attaches the
`Rfm9XManager` asynchronous SPI request/completion interface to
`Rfm9XSimModel`, a plain C++ model of the LoRa register subset used by the
manager. The model is also used directly by the manager's unit tests.
This is a test article, not flight software or a complete radio simulator.

## Interfaces and scheduling

| Port | Purpose |
| --- | --- |
| `spiWriteReadAsync` | Execute one simulated SPI request |
| `spiWriteReadAsyncComplete` | Return the request buffers and status |
| `run` | Deliver one pending SPI completion |
| `airDataIn` / `airDataReturnOut` | Inject received bytes and return the input buffer |
| `airDataOut` | Send a simulated transmitted payload to a byte-stream peer |
| `allocate` / `deallocate` | Supply temporary buffers for the transmitted payload |
| `airReady` | Driver-ready notification, currently ignored |

An SPI transaction is evaluated when requested; its completion is deferred
until `run`. Only one completion can be pending. Connect both the manager and
the simulator to a scheduler, and ensure the manager has at most one SPI
request outstanding. `SimSubtopology` connects the SPI pair but does not
provide scheduler, air-interface, or buffer-manager connections.

The SPI input is guarded, but `run` and `airDataIn` are synchronous and do
not share that guard. The deployment must serialize these handlers and the
model's users; this component does not provide general concurrent access
protection.

## Model behavior and limits

- The model implements the SPI address/write flag, register bursts, a
  256-byte FIFO with an incrementing FIFO pointer, and the LoRa register
  subset needed for configuration, packet TX/RX, IRQ clearing, and status.
  `RegVersion` at `0x42` reads `0x12`. Reset initializes modeled register
  values, including an intentional LoRa standby starting mode; it is not a
  complete power-on emulation.
- SPI byte exchanges advance a synthetic clock. One air-byte step occurs per
  two SPI byte clocks, subject to configurable mode-settle delays. TX takes
  a number of air steps proportional to payload size, asserts `TxDone`, and
  queues the payload. RX similarly advances a staged packet and sets
  `RxDone`, optionally with `PayloadCrcError`. These timings are not LoRa
  time-on-air calculations and stop advancing when SPI activity stops.
- The model buffers at most 2048 incoming bytes, discarding the oldest bytes
  on overflow. It packetizes buffered bytes into chunks up to
  `MAX_PAYLOAD_LENGTH`; a byte stream does **not** preserve original sender
  packet boundaries. Up to eight transmitted packets await retrieval; new
  transmitted packets are not queued if that queue is full.
- `Rfm9XSim` sends each retrieved TX payload through `airDataOut` using a
  temporary allocated buffer, which it deallocates after the synchronous
  call. A missing output drops the packet; an undersized allocation emits
  `SimAllocationFailed`. A connected byte-stream peer must consume the
  buffer during the call.
- Test controls can simulate an absent radio, busy channel, stalled TxDone,
  mode-settle delays, corrupt frames, and RSSI/SNR readbacks. No modulation,
  propagation, realistic RF timing, collisions, or actual CRC calculation is
  modeled. The simulator cannot prove hardware behavior or OTA GDS framing.

### Model constants

| Constant | Value | Meaning |
| --- | --- | --- |
| `REGISTER_COUNT` | `0x80` | Size of the register backing store; covers every 7-bit SPI address |
| `AIR_BUFFER_SIZE` | 2048 | Bound on buffered uplink bytes awaiting packetization |
| `TX_QUEUE_DEPTH` | 8 | Transmitted packets held for retrieval |
| `AIR_CLOCK_DIVISOR` | 2 | SPI byte clocks per simulated air byte |
| `RX_INTER_PACKET_GAP` | 12 | Byte times inserted before the next queued uplink packet, standing in for the preamble/sync that precede a real LoRa frame. Re-armed when the host acknowledges `RxDone` |
| `RSSI_READBACK` | `0x61` | Default `RegPktRssiValue`. 0x61 = 97, and the manager's conversion `-137 + reg` makes this `-40 dBm` |
| `SNR_READBACK` | `0x00` | Default `RegPktSnrValue`; `0 / 4 = 0 dB` |
| `REGISTER_WRITE_HISTORY_SIZE` | 64 | Bound on retained non-FIFO register writes |

Both readback defaults are overridable per test with `setRssiReadback` /
`setSnrReadback`.

### White-box test API

Beyond the SPI interface, `Rfm9XSimModel` exposes three accessors purely for
unit-test assertions:

- `readRegisterValue(address)` returns a stored register value. Dynamically
  synthesized registers (`RegIrqFlags`, `RegModemStat`) are intentionally not
  reachable this way, since they have no backing store to read.
- `clearRegisterWriteHistory()` and `wasRegisterWritten(address, value)`
  observe the bounded write history. This exists for transient values that a
  later write overwrites — notably the `DBM_20` `PA_CONFIG`/`OCP`/`PA_DAC`
  triple — which a final-state register read cannot prove were ever written.
  FIFO data writes are excluded from the history.

### Fidelity limits

Two gaps matter because they are exactly the behaviors the manager was
designed around.

1. **The model cannot reproduce the condition that justifies the
   `SignalDetected` gate.** `modemStat()` returns either `MODEM_CLEAR` or the
   fixed bundle `RX_ONGOING | SIGNAL_DETECTED | SIGNAL_SYNCHRONIZED`, and only
   when the mode field reads continuous RX. It can never report `RxOngoing`
   set with `SignalDetected` clear. "RxOngoing has been observed set on an
   idle receiver" is the stated reason the manager gates on `SignalDetected`
   instead of `RxOngoing`, and no test can exercise that case against this
   model.

2. **The mandatory LoRa-mode-entry ordering has no regression guard.** The
   model's `writeRegister` handler for `RegOpMode` stores the value verbatim
   and only reacts to a change in the mode field (bits 2-0); it never
   inspects bit 7. On real hardware `LongRangeMode` can only be changed while
   the mode field reads `SLEEP`, which is why the manager spends three
   separate writes entering LoRa mode. A regression that collapsed those into
   one write, or that set bit 7 from a non-sleep mode, would still pass
   against this model.

## Verification

The standalone model tests cover register access, FIFO behavior, packet
transmission/reception, and fault controls. Manager tests exercise the model
through the manager's SPI request/completion contract.
