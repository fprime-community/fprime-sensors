# Rfm9X::Rfm9XManager

## Purpose and scope

`Rfm9XManager` is a passive F Prime `Svc.Com` adapter for an SX1276/8-based
RFM9X LoRa radio. Each input buffer is one raw RF packet; it does not frame,
segment, reassemble, or echo application data. A deployment must supply any
framing, routing, and ground gateway needed for an F Prime-over-radio link.

The manager polls the radio over asynchronous SPI and uses LoRa explicit
headers, payload CRC, an eight-symbol preamble (`FIXED_PREAMBLE_LENGTH` in
`Rfm9XRadio.hpp`), and a shared FIFO. Packets contain 1 through
`MAX_PAYLOAD_LENGTH` bytes (255 by default). Both FIFO base addresses are
written to `0x00` (`Rfm9XManager::FIFO_BASE_ADDR`) instead of the datasheet
reset values (`FifoTxBaseAddr = 0x80`, `FifoRxBaseAddr = 0x00`), which would
leave only 128 bytes for TX. This half-duplex single-antenna link never has
TX and RX data resident at once, so both directions use the buffer from
address `0x00`. TX fills the FIFO in standby before requesting TX; RX reads
the completed packet using `FifoRxCurrentAddr`. There is no FSK-style FIFO
streaming. `Rfm9XRadio.hpp`'s `FIFO_SIZE` (256) is referenced only by the
simulation model's backing array; the manager sizes its own transfers from
`FIFO_BASE_ADDR` and `MAX_PACKET_PAYLOAD`.

The component is band-agnostic. `FREQUENCY_HZ` is converted to the `RegFrf`
triple arithmetically, so any `U32` value a `32 MHz`-crystal part can express
is accepted; the library default is only a starting point, not a statement
that this is a 434 MHz part. A deployment selects its own band by overriding
`ManagerCfg.DEFAULT_FREQUENCY_HZ` or by commanding the parameter.

| File | Responsibility |
| --- | --- |
| `Rfm9XManager.fpp` | Ports, commands, parameters, events, and telemetry |
| `Rfm9XManager.cpp` | Lifecycle, RX, queueing, buffer ownership, and F Prime handlers |
| `Rfm9XHelpers.cpp` | SPI request construction, TX state machine, RSSI/SNR conversion |
| `Rfm9XRadio.hpp` | Register constants and parameter-to-register mappings |
| `Rfm9XManagerCfg/Rfm9XManagerCfg.fpp` | Compile-time limits and timing defaults |

## Configuration and operator interface

| Parameter | Library default | Supported values |
| --- | --- | --- |
| `SPREADING_FACTOR` | `SF7` | `SF7`-`SF12`; SF6 requires unsupported implicit-header handling |
| `BANDWIDTH` | `BW_125_KHZ` | 7.8, 10.4, 15.6, 20.8, 31.25, 41.7, 62.5, 125, 250, or 500 kHz |
| `CODING_RATE` | `CR_4_5` | 4/5, 4/6, 4/7, 4/8 |
| `FREQUENCY_HZ` | `ManagerCfg.DEFAULT_FREQUENCY_HZ` (434000000 in the library) | U32 carrier frequency, converted using a 32 MHz crystal |
| `TX_POWER` | `DBM_13` | 5, 10, 13, 17, or 20 dBm on PA_BOOST |

The parameter names above are the FPP identifiers; they are the names an
operator uses. The `FREQUENCY_HZ` default is deliberately indirect: it comes
from `ManagerCfg.DEFAULT_FREQUENCY_HZ`, which a project overrides in its own
`config/` copy of `Rfm9XManagerCfg.fpp`. The library value is 434 MHz; this
reference project overrides it to 915000000 for its installed 900 MHz
RFM9X/RFM95W. Overriding the constant changes the default for every
deployment in that project without changing the component.

These are component defaults, not a guarantee of valid operation for every
board or frequency. Select supported radio hardware and a locally permitted
frequency and power. Match the peer's LoRa configuration. The manager converts
frequency to register values but does not validate the hardware's supported
band or regulatory limits. Low-data-rate optimization is enabled when the
configured symbol period exceeds 16 ms. For `DBM_20`, the configuration
uses the high-power PA DAC and increased overcurrent limit.

The component declares exactly two commands: `TRANSMIT(enabled)` enables or
disables downlink (disabling leaves reception enabled), and `RESET` starts
the optional reset/power-enable pulse and reinitialization, aborting an
active transmission. There is no single command that sets the modem profile,
and no manager `SEND_STRING` command; test commands belong in a
deployment-specific component.

F´ autogenerates `<NAME>_PRM_SET` and `<NAME>_PRM_SAVE` for each of the five
parameters, so ten parameter commands reach the operator in addition to
`TRANSMIT` and `RESET`. Whether a saved value survives a power cycle depends
on the deployment's parameter database.

Applying a profile to the radio is all-or-nothing. `continueInitializeRadio`
reads and converts all five parameters in one step before issuing any profile
register write; an invalid or unmappable value emits `ConfigurationFailed`
and resets the step counter, so no profile register is ever half-written.
Note what that costs on a reconfigure from `READY`: the three LoRa-mode-entry
writes have already pulled the radio out of continuous RX into LoRa standby
by then, and the aborted sequence retries from that entry on every subsequent
tick, so a persistently invalid parameter leaves the radio configured but not
receiving rather than running on the previous profile.

The *parameter set itself* has no such transaction: each `PRM_SET` is
independent and each one triggers its own full reconfigure, so changing all
five fields from the ground means five sequential reconfigures through
intermediate mixed profiles.

A `PRM_SET` triggers reconfiguration only while the lifecycle state is
`READY`; `parameterUpdated` otherwise does nothing, and the new value is
picked up incidentally because an in-progress `CONFIGURE` re-reads all
parameters when it builds the profile table. `parameterUpdated` also does not
inspect `m_txActive`, unlike `RESET`, which explicitly fails an in-flight
transmit. A parameter change during a transmit therefore lets that packet
finish on the old profile and re-enter receive, which the pending
reconfiguration then immediately tears down again.

Events are `ConfigurationFailed`, `SendFailed`, `RadioReady`,
`ResetInitiated`, and `AllocationFailed`. `ConfigurationFailed` carries a
`mode` argument, but the implementation always reports `Receive`: every
bring-up failure is a failure to reach continuous receive, and
`Rfm9XMode::Transmit` is never emitted. `SendFailed` is emitted with
`INVALID_SIZE` (empty or oversized payload) and `QUEUE_FULL` (local hold
full) from the staging path, and `RADIO_FAULT` from transmit abort.
`Rfm9XSendFailure::NOT_READY` is declared in the FPP but never emitted: the
not-ready path in `dataIn_handler` only sets the Com-resume flag, because a
`WARNING_HI` there re-enters ComQueue and can reorder ground DATA chunks.

Telemetry includes `RadioState`, `PacketsTransmitted`, `PacketsReceived`,
`RxCrcErrors`, `LastPacketRssi`, and `LastPacketSnr`. The RSSI conversion is
`-137 + RegPktRssiValue` dBm; SNR is the signed register value divided by
four. Two caveats apply to both channels. The RSSI raw byte is passed through
unsigned and unclamped, so a spurious or garbage read is reported verbatim
(a raw `0xFF` becomes `+118 dBm`) rather than rejected. And both channels are
written on any successful register read, before the packet length is checked:
a frame later discarded for a zero or oversized `RX_NB_BYTES` still updates
RSSI and SNR, so these values can move without a matching
`PacketsReceived` increment. Verify the RSSI conversion for the operating
band and hardware before using it for link-budget decisions.

CRC-failed frames are counted in `RxCrcErrors` and dropped without an event,
by design: corrupted frames are expected on a lossy link and must not spam
WARNING events onto the downlink.

## Deployment and buffer contract

1. Connect the asynchronous SPI request and completion ports to a driver that
   completes every request. Connect `resetGpio` if reset or power control is
   available; the output drives LOW then HIGH. Adjust reset hold and settle
   times for the actual reset circuit or power switch.
   The SPI chip select must be a software-driven GPIO, not the SPI
   peripheral's hardware NSS output. The manager issues one chip-select
   framed transaction per register access (address byte plus data, or an
   address byte plus a payload burst), and a hardware NSS configured to
   assert with peripheral enable does not produce that per-access framing.
   The STM32H753 reference wiring reflects this: `spi.c` configures SPI5 with
   `Init.NSS = SPI_NSS_SOFT` and drives the radio's CS from a separate GPIO.
2. Connect `run` to a periodic scheduler, call `configure(tickPeriodMs)`
   before scheduling, and load the FPP parameters. The constructor assumes a
   1 ms period until `configure` is called. Millisecond settings are rounded
   up to whole ticks.
3. Connect the `Svc.Com` data ports and RX `allocate`/`deallocate` ports.
   The caller retains TX buffer contents until `dataReturnOut` returns the
   buffer and its frame context. RX buffers allocated by the manager are
   delivered on `dataOut` and must be returned through `dataReturnIn`.
4. Choose the TX backpressure mode by wiring `comStatusOut`. When connected,
   an unavailable radio returns the input buffer and reports Com failure for
   an upstream retry path; readiness/resumption is signaled through Com status.
   When unconnected, the manager locally holds pending buffers up to
   `PENDING_TX_DEPTH`, preserving FIFO order. A full hold queue returns the
   buffer and reports `QUEUE_FULL`. Held invalid-size buffers are rejected
   when they reach the head of the queue.

The reference hardware and simulation subtopologies wire the SPI pair only;
the deployment must also connect scheduling, parameters, buffers, and the
appropriate communications or test component. The current STM32 and SAMD
reference deployments use UART for GDS and raw radio packets for testing;
they do not provide an OTA GDS gateway.

The implementation stages SPI, event, telemetry, and status outputs for
dispatch outside its radio lock. The staged-output batch and simulator require
serialized handler execution as in the supported cyclic-executive
deployments; the mutex alone is not a guarantee that arbitrary concurrent
port invocations are safe. Preserve the one-outstanding-SPI-request contract
and serialize callers when adapting the component to another execution model.
After `RESET` abandons an outstanding request, its completion must arrive
before a new request starts: callbacks have no transaction identifier with
which to distinguish an old completion from a new one.

## State and timing

After parameters are loaded, `run` advances optional reset assertion, hold,
and settle, then reads `RegVersion` (`0x42`, expected `0x12`). A failed
detection or configuration is reported and retried. `RadioReady` indicates
configuration completed, but a successful modem-status read is still required
before a send can start.

### LoRa-mode entry ordering

`continueInitializeRadio` spends its first three `CONFIGURE` steps on three
separate single-register writes to `RegOpMode`, in this exact order:

1. `SLEEP` (`0x00`)
2. `LONG_RANGE_MODE | SLEEP` (`0x80`)
3. `LONG_RANGE_MODE | STANDBY` (`0x81`)

This is a hardware constraint, not a stylistic one: `LongRangeMode` is bit 7
of `RegOpMode` and can only be changed while the mode field reads `SLEEP`.
Writing LoRa mode and a non-sleep mode in one access, or setting bit 7 from
any mode other than sleep, does not take effect. Step 1 guarantees sleep
regardless of the mode the radio was left in, step 2 flips the bit under that
precondition, and step 3 leaves the part in LoRa standby, which is where the
FIFO may be loaded and the profile registers written.

Once configured, the bit must stay set. Every later mode request goes through
`issueRequestMode`, which ORs `LONG_RANGE_MODE` back in and masks the caller's
value to the mode field, so a standby/TX/RX request can never silently drop
the radio back into FSK mode.

### Modem profile table

Step 3's completion builds a 16-entry address/value table
(`CONFIG_TABLE_SIZE`) from the current parameters, once, and subsequent steps
walk it one register write per step. Reading and validating the parameters
happens entirely before the first table write, so a bad parameter aborts with
`ConfigurationFailed` without having partially reprogrammed the radio.

What the table decides, rather than a register listing:

- **Carrier frequency** is three entries (`FRF_MSB/MID/LSB`) from
  `frequencyToFrf(FREQUENCY_HZ)`, i.e. `freqHz * 2^19 / 32 MHz`.
- **Transmit power** is three entries (`PA_CONFIG`, `OCP`, `PA_DAC`) taken as
  a set from `getTxPowerSetting(TX_POWER)`. PA output power, the overcurrent
  trim, and the high-power PaDac option are deliberately one decision: the
  `DBM_20` setting is invalid without both the PaDac enable and the raised
  OCP trim.
- **`MODEM_CONFIG_1`** is `bwReg | crReg`, with `ImplicitHeaderModeOn` left
  clear: explicit-header mode is the only supported framing, which is also
  why SF6 is excluded from the `SpreadingFactor` enum.
- **`MODEM_CONFIG_2`** is `(sfReg << 4) | 0x04`. The `0x04` sets
  `RxPayloadCrcOn`, so the hardware CRC is always on and CRC results are
  reported by the radio rather than computed in software.
- **`MODEM_CONFIG_3`** carries `LowDataRateOptimize` only when
  `needsLowDataRateOptimize` finds the configured symbol period above 16 ms.
  The decision is derived from the chosen SF/BW pair, not hardcoded per
  profile.
- **Preamble** is two entries from `FIXED_PREAMBLE_LENGTH` (8 symbols) and is
  not a parameter: both ends must agree, so it is an invariant of the
  component.
- **`MAX_PAYLOAD_LENGTH`** is programmed from `MAX_PACKET_PAYLOAD`, so the
  radio itself enforces the same ceiling the software buffers are sized for.
- **Both FIFO base addresses** are set to `0x00`, as described above.
- **`DIO_MAPPING_1`** is set to the `RxDone` mapping as the resting state;
  the TX sequence flips it to `TxDone` before each send and back afterwards.
- **`SYMB_TIMEOUT_LSB`** is written as `0x64`.

After the table, one write clears all IRQ flags (write-one-to-clear) to
discard residue from before configuration, and a final mode request enters
continuous RX. That request's completion is what promotes the state to
`READY`.

### FIFO pointer discipline

The FIFO is one buffer with two pointer conventions, so each direction must
position `RegFifoAddrPtr` itself before touching the data register.

Transmit (`advanceTransmit`, one SPI access per state): request standby →
write `FIFO_ADDR_PTR = FIFO_BASE_ADDR` → write `PAYLOAD_LENGTH` = buffer size
→ map DIO0 to `TxDone` → burst-write the payload into the FIFO data register
→ request TX. The whole payload is written in one burst while in standby;
the LoRa FIFO cannot be filled in any other mode and needs no in-flight
top-up, so there is no FSK-style streaming state. The sequence then polls
`IRQ_FLAGS` for `TxDone`, clears it, restores the DIO0 `RxDone` mapping, and
requests continuous RX again.

Receive (`continueReceivePoll`): read `RX_NB_BYTES` for the length → read
`FIFO_RX_CURRENT_ADDR` for where the packet actually landed → write that
address into `FIFO_ADDR_PTR` → burst-read exactly that many bytes. The
current-address read is required because in continuous RX the radio chooses
where in the buffer the packet starts; the receiver cannot assume the base
address.

TX and RX advance as bounded SPI steps with at most one request outstanding.
TX attempts RX recovery on SPI failure or `TxDone` timeout. RX polls modem
status and IRQ flags, drops and counts CRC-error packets, reads RSSI/SNR and
packet length, then reads and delivers the FIFO payload. `PacketsReceived`
counts successful FIFO reads, even if a subsequent buffer allocation fails.

### Channel-busy gate

The gate samples `RegModemStat` (`0x18`) bit 0, `SignalDetected`, in the
`RX_CHECK_BUSY` step. That is one sample per *complete* RX poll chain, not
one per `run` tick: the chain only returns to `RX_IDLE` after the whole
read/clear/read sequence finishes, so under steady traffic the cached value
can be several SPI completions old. Staleness therefore tracks the RX poll
cadence and SPI completion latency, not the scheduler period.

The cached value is latched to busy at five points — construction, entry into
`READY`, `beginResetSequence`, `parameterUpdated`'s reconfigure trigger, and
any failed status read — and is only cleared by a successful read that shows
no signal. There is no timeout: if status reads keep failing, the gate stays
closed indefinitely. While closed it blocks `dataIn_handler` from starting a
transmit, `downlinkBlocked`, `tryStartPendingTransmit`, and
`maybeResumeComStatus`.

`RxOngoing` alone is not used as a gate because it was observed set while
idle. This cached signal check and the holdoffs are best-effort pacing, not
collision-free channel assessment, listen-before-talk, or evidence of
regulatory compliance.

### Half-duplex contention is not a polling problem

The SX1276 is half-duplex with a single antenna path: the receive front end is
not listening while the part is transmitting. A node therefore cannot receive
during its own downlink, and `TX_TX_HOLDOFF_MS` (500 ms by default) only
spaces *its own* consecutive transmits apart.

This was observed on hardware outside this repository, in the
`RadioGateway` demo (`github.com/Iva-L/RadioGateway`, `Core/Src/main.c`):
uplink commands sent back-to-back land inside the flight side's own transmit
windows and are physically missed. Live register inspection showed `RxDone`
never asserting for those frames, so it is not CRC corruption or a dropped
payload — the frame was never received at all. Polling the IRQ flags faster,
or adding a DIO0 interrupt, cannot recover these frames for the same reason.
That is the standing rationale for this component having no DIO0 interrupt
port: a hardware interrupt would reduce RX latency but would not change which
frames exist to be received. Sparse or paced uplink is unaffected; rapid
command bursts into a transmitting node will lose frames.

### Timing defaults

`Rfm9X.ManagerCfg` defaults are 5000 ms TX-done timeout, 500 ms post-RX and
post-TX holdoffs, 1000 ms RX-holdoff starvation bound, 1 ms reset hold, 6 ms
reset settle, 255-byte maximum payload, and eight local pending-TX entries.
The local hold path observes post-TX pacing but ignores the post-RX holdoff;
the Com retry path observes both. The TX timeout is advanced by completed
status polls, so scheduler and SPI completion latency affect elapsed time.
Tune the timeout for the selected LoRa profile and maximum payload; the
default is not a guarantee for every spreading-factor/bandwidth combination.

## Verification

The manager unit tests use the [register model](../../Rfm9XSim/docs/sdd.md)
to exercise initialization, register mapping, TX/RX, ownership, queueing,
reset, CRC errors, status gating, and failures. The simulator is not RF
hardware and cannot validate signal integrity, timing, power, or range.
The reference projects have reported a physical raw-string echo using earlier
firmware; repeat hardware testing after firmware or topology changes.
