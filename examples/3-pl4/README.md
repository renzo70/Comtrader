# An ATP `.pl4` file: read, measured and drawn

An ATP run in its binary `.pl4` file, read as it is: no conversion.

The case is the 230 kV relay-testing system of IEEE PSRC report 074, from
its Main.dat and Appendix B: two sources behind their sequence impedances,
a synchronous machine behind a line and a transformer, the 45-mile
untransposed double-circuit line, and line L3 tapped at its first junction.
At the L3 remote end, BUS3, a 2000/5 CT and a CCVT feed the relay. Phase a
faults to ground at the tap point, through 1 Ω, at 24.8 ms; the three
terminals of the faulted line trip at their current zeros after 57.8 ms.
The deck is [`psrc074.atp`](psrc074.atp); `psrc074.pl4` is its ATP run
(100 kHz, 0.15 s, 36 channels: the three phases of the tap point and of
BUS1, BUS2, BUS3 and BUS4, the currents of the nine breaker poles, the
fault current, and the CT and CCVT secondaries at BUS3).

```
./run.sh        # uses ../../build/comtrader, or $COMTRADER
```

![](out/system.png)

The fault seen across the system ([`system.json`](system.json)). On top,
phase a in the cycle to 45 ms, measured from the run: its voltage at the
tap point and at each bus, and the fault current with what each end
feeds it (7.7 kV at the tap point is the 7.70 kA through the 1 Ω); and
what the deck sets, the fault and the trip. Below, phase a collapses at
the tap point and sags at every bus, less the farther the bus (BUS3,
behind its strong source, hardly moves); the three ends feed it, BUS1
the most; the nine poles clear at their current zeros between 60 and
68 ms. Once the line is open, phase a stays at zero through the fault
and phases b and c keep the charge trapped on the line.

![](out/relay.png)

What the relay at BUS3 receives ([`relay.json`](relay.json)). Only phase a
is set against its primary: the CCVT secondary multiplied by 2000 and the
CT secondary by 400, their nominal ratios (`"gain"`), each over its
primary. Below, the three secondaries as the relay gets them. The summary
gives the same comparison in phasors, over the cycle to 20 ms and the
cycle to 50 ms: the CT follows its primary within 0.03 %, while the CCVT
reads 1 % high before the fault and 0.6 % during it, 7° behind in both.

## Reading it

```
$ comtrader open psrc074.pl4 --as psrc
opened psrc: 36 analog, 0 digital, 15001 samples @ 100000 Hz
$ comtrader channels psrc
A V_BUS3A
...
A I_L3RCTC_GND
```

The channel names come from the `.pl4` file: `V_BUS3A` is the voltage of
node BUS3A, `V_L3RVTA` the CCVT secondary, `I_L3RBKA_L3F7A` the current of
the breaker pole between L3RBKA and L3F7A, `I_L3RCTA_GND` the CT secondary
through its burden, `I_L1F3A_FLT` the fault current.

## Across the system

The three phases of each bus in sequence components, before the fault
(20 ms) and during it (45 ms):

```
$ comtrader sequence --abc "psrc.V_L1F3A,V_L1F3B,V_L1F3C" --at 0.045 --freq 60
psrc.V_L1F3A,V_L1F3B,V_L1F3C at 0.045 s:
  positive: 105095 V @ -73.16 deg
  negative: 28179 V @ 110.19 deg
  zero:     74131 V @ 111.04 deg
  unbalance (negative/positive): 26.813 %
```

| bus | V1 before | V1 during | V2 during | V0 during |
|---|---|---|---|---|
| tap point | 132.3 kV | 105.1 kV | 28.2 kV | 74.1 kV |
| BUS1 | 135.3 kV | 122.5 kV | 13.0 kV | 25.4 kV |
| BUS2 | 131.0 kV | 113.6 kV | 17.5 kV | 42.9 kV |
| BUS3 | 124.8 kV | 121.5 kV | 3.3 kV | 2.7 kV |

The negative and zero sequences fall from the fault outwards; BUS3, on its
own 175 kV source, keeps almost all of its voltage. The currents each
terminal feeds into the fault, phase a, during it:

```
$ comtrader phasor psrc.I_BUS1A_L1F1A,I_L1F7A_BUS2A,I_L3RBKA_L3F7A,I_L1F3A_FLT --at 0.045 --freq 60
psrc.I_BUS1A_L1F1A: 4273.1 A @ -144.77 deg (f=60)
psrc.I_L1F3A_FLT: 7699.1 A @ -139.96 deg (f=60)
psrc.I_L1F7A_BUS2A: 1507.8 A @ 53.55 deg (f=60)
psrc.I_L3RBKA_L3F7A: 1941.8 A @ -139.63 deg (f=60)
```

BUS1 feeds 4.27 kA, BUS3 1.94 kA, and BUS2 1.51 kA (its breaker current is
measured towards BUS2, hence the 180° turn). When each pole stops
conducting, from `intervals`:

```
$ comtrader intervals psrc.I_L3RBKA_L3F7A,I_L3RBKB_L3F7B,I_L3RBKC_L3F7C --above 50 --freq 60
psrc.I_L3RBKA_L3F7A above 50 A:
  flows          0.0 ms  to      64.1 ms  for    64.1 ms  (from the record's start)
...
$ comtrader intervals psrc.I_L1F3A_FLT --above 500 --freq 60
psrc.I_L1F3A_FLT above 500 A:
  flows         24.8 ms  to      64.2 ms  for    39.4 ms
```

| poles | a | b | c |
|---|---|---|---|
| BUS1 | 64.3 ms | 67.2 ms | 64.6 ms |
| BUS2 | 63.4 ms | 64.5 ms | 62.0 ms |
| BUS3 | 64.1 ms | 64.3 ms | 60.5 ms |

The trip command goes at 57.8 ms; each pole opens at its next current zero,
and the fault current lasts 39.4 ms.

## Primary and secondary

A `.pl4` file does not record the system frequency, so the phasor commands
are given `--freq 60`. Phase a, RMS, before the fault (20 ms) and during it
(50 ms):

| | V BUS3 | V CCVT | ratio | I breaker | I CT | ratio |
|---|---|---|---|---|---|---|
| before | 124.75 kV ∠111.1° | 63.03 V ∠104.0° | 1979 | 258.7 A ∠178.5° | 0.6467 A ∠178.5° | 400.0 |
| during | 115.33 kV ∠38.9° | 58.02 V ∠31.9° | 1988 | 1963.9 A ∠−41.0° | 4.911 A ∠−41.0° | 399.9 |

```
$ comtrader phasor psrc.V_BUS3A,V_L3RVTA,I_L3RBKA_L3F7A,I_L3RCTA_GND,I_L1F3A_FLT --at 0.05 --freq 60
psrc.I_L1F3A_FLT: 7801.7 A @ -40.90 deg (f=60)
psrc.I_L3RBKA_L3F7A: 1963.9 A @ -41.02 deg (f=60)
psrc.I_L3RCTA_GND: 4.9111 A @ -40.98 deg (f=60)
psrc.V_BUS3A: 115333 V @ 38.87 deg (f=60)
psrc.V_L3RVTA: 58.021 V @ 31.91 deg (f=60)
```

The CT keeps its ratio and its angle through the fault. The CCVT of this
model reads 1979:1 against its nominal 2000:1 and lags its primary by
7.1°. Of the 7.8 kA in the fault, BUS3 feeds 1.96 kA.

## What the relay sees

The CT secondaries during the fault, in sequence components:

```
$ comtrader sequence --abc psrc.I_L3RCTA_GND,I_L3RCTB_GND,I_L3RCTC_GND --at 0.05 --freq 60
psrc.I_L3RCTA_GND,I_L3RCTB_GND,I_L3RCTC_GND at 0.05 s:
  positive: 1.3232 A @ -30.55 deg
  negative: 1.8742 A @ -44.49 deg
  zero:     1.7435 A @ -45.09 deg
  unbalance (negative/positive): 141.64 %
```

At this end the fault shows mostly as unbalance: the negative and zero
sequence exceed the positive. Over the whole run the fault current peaks at
13.4 kA, the BUS3 breaker at 3.58 kA and the CT secondary at 8.95 A, which
is 3.58 kA over 400: the CT keeps its ratio at the peak too.

```
$ comtrader stats psrc.I_L1F3A_FLT,I_BUS1A_L1F1A,I_L1F7A_BUS2A,I_L3RBKA_L3F7A,I_L3RCTA_GND,V_L3RVTA --metric abs_max
psrc.I_BUS1A_L1F1A: abs_max=7240.8 A
psrc.I_L1F3A_FLT: abs_max=13422 A
psrc.I_L1F7A_BUS2A: abs_max=2650.7 A
psrc.I_L3RBKA_L3F7A: abs_max=3582.6 A
psrc.I_L3RCTA_GND: abs_max=8.9499 A
psrc.V_L3RVTA: abs_max=89.15 V
```

## Files

| file | what it is |
|---|---|
| `psrc074.atp` | the case, an ATP deck |
| `psrc074.pl4` | its ATP run (binary `.pl4`) |
| `system.json`, `relay.json` | the two pages: axes, channels, colours, ratios |
| `run.sh` | every step, from `comtrader init` to the pages |
| `out/` | the pages, as PNG and PDF |

[`../4-pl4-to-comtrade`](../4-pl4-to-comtrade) converts this run to COMTRADE.
