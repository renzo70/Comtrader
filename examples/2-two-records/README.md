# Two records of one relay

Two COMTRADE records from the same SEL-421 line relay, 47 minutes apart:
50 Hz, 2 kHz, 14 analog and 416 digital channels each. Both are a fault
between phases a and b that the relay trips in zone 1, and they look
alike. One project holds both: they are measured side by side, put on
one time base, and their elements read as one sequence of events. Then
the distance its mho elements measured is followed through the fault,
to find why zone 1 took more than 200 ms to trip a fault well inside its
reach. The records are
real; their dates were set to 1 January 2000 (the times of day are kept)
and the relay's header files are left out.

```
./run.sh        # uses ../../build/comtrader, or $COMTRADER
```

## Two records in one project

```
$ comtrader open sel421_ab_1705.cfg --as f1
$ comtrader open sel421_ab_1752.cfg --as f2
$ comtrader info f1        # start 17:05:14.212334, trigger 17:05:14.313897
$ comtrader info f2        # start 17:52:35.670334, trigger 17:52:35.771562
```

Every channel is named by its record, `f1.IAW` and `f2.IAW`, and a list
carries the record: `f1.VAY,IAW` is `f1.VAY` and `f1.IAW`. `soe --summary`
gives, in each, the digital channels that change: 52 of 416 in the first,
51 in the second.

## The same fault, twice?

Phase a, before the fault (50 ms into the record) and during it (150 ms):

```
$ comtrader phasor f1.VAY,IAW f2.VAY,IAW --at 0.05
f1.IAW: 519.03 A @ 131.08 deg (f=50)
f1.VAY: 132.37 kV @ 119.65 deg (f=50)
f2.IAW: 519.08 A @ 161.25 deg (f=50)
f2.VAY: 132.35 kV @ 149.83 deg (f=50)
$ comtrader phasor f1.VAY,IAW f2.VAY,IAW --at 0.15
f1.IAW: 1083.7 A @ 149.44 deg (f=50)
f1.VAY: 58.25 kV @ 61.84 deg (f=50)
f2.IAW: 1086.7 A @ -179.92 deg (f=50)
f2.VAY: 57.903 kV @ 92.56 deg (f=50)
```

The magnitudes agree within 0.3 %, before the fault and during it. The
angles do not: every phasor of the second record is 30.2° ahead of the
first. 30.2° at 50 Hz is 1.68 ms, so the second record is that much
early on the wave. Putting it 1.68 ms later lays one record on the other:

```
$ comtrader align --set f2 --offset 0.00168
$ comtrader phasor f1.VAY,IAW f2.VAY,IAW --at 0.15
f1.IAW: 1083.7 A @ 149.44 deg (f=50)
f1.VAY: 58.25 kV @ 61.84 deg (f=50)
f2.IAW: 1089.1 A @ 153.13 deg (f=50)
f2.VAY: 58.021 kV @ 65.15 deg (f=50)
```

From here on every time is project time, the same instant in both.
The 3.3–3.7° that remain are 0.18 ms: 1.68 ms is not a whole number of
0.5 ms samples, and a phasor window starts on a sample.

## What fault

```
$ comtrader sequence --abc f1.IAW,IBW,ICW --at 0.15
f1.IAW,IBW,ICW at 0.15 s:
  positive: 884.73 A @ 137.62 deg
  negative: 282.35 A @ -170.68 deg
  zero:     1.068 A @ 154.98 deg
  unbalance (negative/positive): 31.913 %
$ comtrader sequence --abc f1.VAY,VBY,VCY --at 0.15
f1.VAY,VBY,VCY at 0.15 s:
  positive: 65.176 kV @ 123.94 deg
  negative: 63.944 kV @ -2.39 deg
  zero:     0.043535 kV @ -101.74 deg
  unbalance (negative/positive): 98.109 %
```

No zero sequence (1 A against 885 A), and a negative-sequence voltage as
large as the positive: a fault between a and b, without ground. The
second record gives the same: 891, 285 and 1.0 A.

## What the distance elements measured

A mho element of a distance relay does not compare an impedance with a
circle point by point: it measures a distance `m` along the line angle,

    m = Re(V · conj(Vp)) / Re(1∠θ · I · conj(Vp))

with V and I those of the loop (for a-b: Va − Vb and Ia − Ib), θ the
angle of the line, and Vp the positive-sequence voltage with memory,
turned to the loop. m > 0 is a fault in front, m < 0 one behind, and the
element of a zone picks up for 0 < m < its reach. `impedance --mho`
computes it from the record, every quarter cycle, with the relay's
cosine filter; `--secondary` gives secondary ohms (the ratios in the
cfg), the unit of the relay's settings:

```
$ comtrader impedance --loop ab --mho 76.01 --secondary --v f1.VAY,VBY,VCY --i f1.IAW,IBW,ICW
impedance f1 mab: 96 points -> mAB (ohm, secondary)
```

The settings of this relay: line angle 76.01°, zone 1 reaching 3.12 Ω
and zone 2 4.58 Ω in front, zone 3 1.25 Ω behind (secondary ohms; CT
200:1, VT 2000:1). They are the bands of the figures. The relay keeps
its own m in its compressed event file, not in the COMTRADE; these are
computed, with a memory of 16 cycles (`--memory`, in seconds).

Each record, as one page: the summary on top (phase a before the
fault; phases a and b at the trip, with V2 and I0, which say a to b
without ground; the m of the a-b loop at the trip; when 32QR, TRIP and
3PO first pick up, from the trigger, as the x axis), the voltages and
currents, their sequence components, the m of the three phase loops
on a signed logarithmic axis, and the elements, each a bar while it is
active (`soe` gives the instants).

![](out/report_1705.png)

The second record gives the same page: `out/report_1752.png`. One spec,
`report.json`, draws both: its channels name no record, and
`plot --record f2` says whose they are.

## Why zone 1 waited

In time, from the trigger of the first record:

```
$ comtrader table f1.mAB f2.mAB --window 0.08,0.3 --dt 0.01 --transpose
ms→trig  f1.mAB [ohm]  f2.mAB [ohm]
───────────────────────────────────
  -22.1         566.4         489.3
  -12.1         192.6         30.93
   -2.1        -1.478         3.315
    7.9        0.9292        0.2093
   17.9        -1.278        -0.863
  ...
   67.9        -2.624        -2.951
   77.9         23.56         116.7
   87.9         6.343         14.51
   97.9         4.565          6.39
  107.9         3.313         3.894
  117.9         2.808         3.304
  127.9         2.576         2.912
  ...
  187.9         1.968         2.061
```

Before the fault the a-b loop measures load, some 500 Ω. For the first
70 ms of the fault m wanders around zero, now in front, now behind: the
fault is close to the relay, and the relay itself cannot tell its side.
Its elements say the same (the sequence of events below): the
positive-sequence directional element (F32P) drops out, the
negative-sequence one reads forward for 2.5 ms and then reverse, and
the reverse zone 3 picks up for 7.5 ms.

Then m settles in front, and falls through zone 2 and into zone 1:
under 3.12 Ω from about 115 ms after the trigger in the first record
and 120 ms in the second, and it stays there. Zone 1 does not pick up.
It picks up 75 ms later, at the instant the forward directional element
comes back. With no record named, `soe` merges the elements of both, in
project time, and counts the ms from the first record's trigger:

```
$ comtrader soe --ch HSDQF,32QF,F32P,32QR,Z3P,Z1P,TRIP,3PO
      t/s  ms→trig  edge  channel
   0.0845    -17.1  rise  f1.32QF
   0.0845    -17.1  rise  f1.HSDQF
...
   0.0895    -12.1  fall  f1.F32P
  0.09068    -10.9  rise  f2.32QR
  0.09068    -10.9  fall  f2.F32P
...
    0.097     -4.6  rise  f1.32QR
   0.0995     -2.1  rise  f1.Z3P
...
  0.29818    196.6  rise  f2.F32P
  0.29818    196.6  rise  f2.TRIP
  0.29818    196.6  rise  f2.Z1P
   0.2995    197.9  rise  f1.F32P
   0.2995    197.9  rise  f1.TRIP
   0.2995    197.9  rise  f1.Z1P
...
  0.41818    316.6  rise  f2.3PO
   0.4195    317.9  rise  f1.3PO
```

Zone 1 trips with F32P, in both records, to the sample. At the trip m
is 1.93 Ω and 1.91 Ω, well inside zone 1 (3.12 Ω), not at its edge:

```
$ comtrader impedance --loop ab --mho 76.01 --secondary --v f1.VAY,VBY,VCY --i f1.IAW,IBW,ICW --at 0.2995
f1 mab: 1.932 ohm secondary (t=0.2995)
$ comtrader impedance --loop ab --mho 76.01 --secondary --v f2.VAY,VBY,VCY --i f2.IAW,IBW,ICW --at 0.29818
f2 mab: 1.907 ohm secondary (t=0.29818)
```

What held zone 1 for 75 ms was not the measured distance but the
direction: the element is supervised by the directional elements, and
none of them read forward from 12 ms before the trigger to 197 ms
after it. The memory of the polarizing voltage changes when m enters
zone 1 (without memory it is sooner, with one that never fades, later),
but in every case well before the trip. The three poles are open 120.0 ms after each trip.

## The two records side by side

![](out/two_records.png)

Aligned on the wave, the two records are one: the currents lie on each
other, and the m of the second (crosses) follows the first (circles)
through the whole fault, out of the reverse zone and into zone 1, to the
trip. The elements of both, in pairs, pick up within a sample or two of
each other; the summary on top gives each record's trip, its m at the
trip, and when its breaker opened.

## Files

| file | what it is |
|---|---|
| `sel421_ab_1705.cfg`, `.dat` | the first record (COMTRADE 1999, binary) |
| `sel421_ab_1752.cfg`, `.dat` | the second, 47 minutes later |
| `report.json` | the report page of one record (`plot --record`) |
| `fig_compare.json` | the two records side by side |
| `run.sh` | every step, from `comtrader init` to the figures |
| `out/` | the figures, as PNG and PDF |
