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
(100 kHz, 0.15 s, 16 channels).

```
./run.sh        # uses ../../build/comtrader, or $COMTRADER
```

![](out/psrc074.png)

In the figure the CCVT secondary is multiplied by 2000 and the CT secondary
by 400, their nominal ratios (`"gain"` in [`fig.json`](fig.json)), so each
lies on its primary: BUS3 voltage, phase a, and the current of the BUS3
breaker. The bottom axis is what reaches the relay: the three CT
secondaries, in amperes.

## Reading it

```
$ comtrader open psrc074.pl4 --as psrc
opened psrc: 16 analog, 0 digital, 15001 samples @ 100000 Hz
$ comtrader channels psrc
A V_BUS3A
...
A I_L3RCTC_GND
```

The channel names come from the `.pl4` file: `V_BUS3A` is the voltage of
node BUS3A, `V_L3RVTA` the CCVT secondary, `I_L3RBKA_L3F7A` the current of
the breaker pole between L3RBKA and L3F7A, `I_L3RCTA_GND` the CT secondary
through its burden, `I_L1F3A_FLT` the fault current.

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
psrc.I_L1F3A_FLT: 7801.65 A @ -40.9029 deg (f=60)
psrc.I_L3RBKA_L3F7A: 1963.91 A @ -41.017 deg (f=60)
psrc.I_L3RCTA_GND: 4.91111 A @ -40.9846 deg (f=60)
psrc.V_BUS3A: 115333 V @ 38.8696 deg (f=60)
psrc.V_L3RVTA: 58.021 V @ 31.9142 deg (f=60)
```

The CT keeps its ratio and its angle through the fault. The CCVT of this
model reads 1979:1 against its nominal 2000:1 and lags its primary by
7.1°. Of the 7.8 kA in the fault, BUS3 feeds 1.96 kA.

## What the relay sees

The CT secondaries during the fault, in sequence components:

```
$ comtrader sequence --abc psrc.I_L3RCTA_GND,I_L3RCTB_GND,I_L3RCTC_GND --at 0.05 --freq 60
positive: 1.32324 A @ -30.5542 deg
negative: 1.87419 A @ -44.4948 deg
zero:     1.74353 A @ -45.0897 deg
unbalance (negative/positive): 141.637 %
```

At this end the fault shows mostly as unbalance: the negative and zero
sequence exceed the positive. Over the whole run the fault current peaks at
13.4 kA and the CT secondary at 8.95 A:

```
$ comtrader stats psrc.I_L1F3A_FLT,I_L3RCTA_GND,V_L3RVTA --metric abs_max
psrc.I_L1F3A_FLT: abs_max=13421.569336 A
psrc.I_L3RCTA_GND: abs_max=8.949895 A
psrc.V_L3RVTA: abs_max=89.15036 V
```

## Files

| file | what it is |
|---|---|
| `psrc074.atp` | the case, an ATP deck |
| `psrc074.pl4` | its ATP run (binary `.pl4`) |
| `fig.json` | the figure: axes, channels, colours, ratios |
| `run.sh` | every step, from `comtrader init` to the figure |
| `out/` | the figure, as PNG and PDF |

[`../3-pl4-to-comtrade`](../3-pl4-to-comtrade) converts this run to COMTRADE.
