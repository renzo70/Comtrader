# Two records of the same fault

Two COMTRADE records from the same SEL-421 line relay, 47 minutes apart:
50 Hz, 2 kHz, 14 analog and 416 digital channels each. Both are a fault
between phases a and b that the relay trips in zone 1. One project holds
both: they are measured side by side, put on one time base, and their
elements read as one sequence of events. Then the impedance the relay
measured is followed, until the moment it tripped. The records are
real; their dates were set to 1 January 2000 (the times of day are kept)
and the relay's header files are left out.

```
./run.sh        # uses ../../build/comtrader, or $COMTRADER
```

![](out/two_records.png)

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

## The same fault, twice

Phase a, before the fault (50 ms into the record) and during it (150 ms):

```
$ comtrader phasor f1.VAY,IAW f2.VAY,IAW --at 0.05
f1.IAW: 519.03 A @ 131.08 deg (f=50)
f1.VAY: 132.368 kV @ 119.655 deg (f=50)
f2.IAW: 519.082 A @ 161.247 deg (f=50)
f2.VAY: 132.35 kV @ 149.829 deg (f=50)
$ comtrader phasor f1.VAY,IAW f2.VAY,IAW --at 0.15
f1.IAW: 1083.7 A @ 149.439 deg (f=50)
f1.VAY: 58.2499 kV @ 61.8432 deg (f=50)
f2.IAW: 1086.72 A @ -179.922 deg (f=50)
f2.VAY: 57.9033 kV @ 92.5564 deg (f=50)
```

The magnitudes agree within 0.3 %, before the fault and during it. The
angles do not: every phasor of the second record is 30.2° ahead of the
first. 30.2° at 50 Hz is 1.68 ms, so the second record is that much
early on the wave. Putting it 1.68 ms later lays one record on the other:

```
$ comtrader align --set f2 --offset 0.00168
$ comtrader phasor f1.VAY,IAW f2.VAY,IAW --at 0.15
f1.IAW: 1083.7 A @ 149.439 deg (f=50)
f1.VAY: 58.2499 kV @ 61.8432 deg (f=50)
f2.IAW: 1089.1 A @ 153.126 deg (f=50)
f2.VAY: 58.0214 kV @ 65.147 deg (f=50)
```

From here on every time is project time, the same instant in both.
The 3.3–3.7° that remain are 0.18 ms: 1.68 ms is not a whole number of
0.5 ms samples, and a phasor window starts on a sample. In the figure the two records' currents (solid and dashed) lie
one on the other.

## What fault

```
$ comtrader sequence --abc f1.IAW,IBW,ICW --at 0.15
positive: 884.726 A @ 137.623 deg
negative: 282.346 A @ -170.677 deg
zero:     1.06796 A @ 154.983 deg
$ comtrader sequence --abc f1.VAY,VBY,VCY --at 0.15
positive: 65.176 kV @ 123.943 deg
negative: 63.9438 kV @ -2.39371 deg
zero:     0.0435351 kV @ -101.738 deg
```

No zero sequence (1 A against 885 A), and a negative-sequence voltage as
large as the positive: a fault between a and b, without ground. The
second record gives the same: 891, 285 and 1.0 A.

## Both records, one sequence of events

With no record named, `soe` merges every record in project time:

```
$ comtrader soe --ch HSDQF,32QF,32QR,Z3P,Z1P,TRIP,3PO
0.0845  f1.32QF -> 1
0.0845  f1.HSDQF -> 1
0.08568  f2.HSDQF -> 1
0.08568  f2.32QF -> 1
...
0.097  f1.32QR -> 1
0.0995  f1.Z3P -> 1
0.10068  f2.Z3P -> 1
...
0.29818  f2.Z1P -> 1
0.29818  f2.TRIP -> 1
0.2995  f1.TRIP -> 1
0.2995  f1.Z1P -> 1
...
0.41818  f2.3PO -> 1
0.4195  f1.3PO -> 1
```

Both records tell the same story. The fault is detected (HSDQF) and the
negative-sequence directional element reads forward (32QF) for 2.5 ms,
then reverse (32QR). Zone 3 (Z3P) picks up for 7.5 ms. Then, for
190 ms, none of these elements. Zone 1 (Z1P) picks up and trips at once, and the
three poles are open (3PO) 120.0 ms after the trip, in both records. From
the first detection to the trip: 215.0 ms in the first, 212.5 ms in the
second.

## The impedance the relay saw

`impedance` gives the apparent impedance of a loop, as a distance element
measures it: for the a-b loop, (Va − Vb)/(Ia − Ib), in primary ohms, with
the relay's own cosine filter. Every quarter cycle, it is a series to tabulate
and to draw. At one instant, it is a value:

```
$ comtrader impedance --loop ab --v f1.VAY,VBY,VCY --i f1.IAW,IBW,ICW
$ comtrader impedance --loop ab --v f2.VAY,VBY,VCY --i f2.IAW,IBW,ICW
$ comtrader table f1.Zab_mag,Zab_ang f2.Zab_mag,Zab_ang --window 0.09,0.3 --dt 0.02 --transpose
ms→trig  f1.Zab_mag [ohm]  f1.Zab_ang [deg]  f2.Zab_mag [ohm]  f2.Zab_ang [deg]
  -12.1             69.17            -10.55             55.77             12.41
    7.9             7.595             80.11             6.601             64.57
   27.9             6.431             74.38             7.053             74.28
   47.9              6.23             63.23              6.12             65.03
   67.9             6.064             66.76             6.025             63.39
   87.9             5.822             64.55             5.926             63.53
  107.9             5.642             61.37             5.677             60.58
  127.9             5.451             59.35             5.506             58.42
  147.9             5.304             56.96             5.368             56.42
  167.9             5.169             54.49             5.209             54.11
  187.9             5.044             52.53             5.085             52.12
  194.6             4.997             50.49             4.936             51.06
```

During the fault the impedance does not stand still: it falls from 6.2 Ω
to 5.0 Ω in 150 ms, and its angle from 63° to 51°. Zone 1 picks up
when it crosses 5 Ω. At each trip:

```
$ comtrader impedance --loop ab --v f1.VAY,VBY,VCY --i f1.IAW,IBW,ICW --at 0.2995
f1 Zab: 3.111 +3.899j ohm = 4.988 ohm @ 51.41 deg (t=0.2995)
$ comtrader impedance --loop ab --v f2.VAY,VBY,VCY --i f2.IAW,IBW,ICW --at 0.29818
f2 Zab: 3.07 +3.874j ohm = 4.943 ohm @ 51.61 deg (t=0.29818)
```

4.99 Ω at 51.4° and 4.94 Ω at 51.6°: the relay trips at the same point of
the R-X plane both times, within 1 %. That point is the edge of its
zone 1 on this path, measured twice from the records alone, without its
settings.

<img src="out/two_records_rx.png" width="330">

On the R-X plane (`fig_rx.json`, the series `Zab_X` drawn against
`Zab_R`), the two records follow one path, from two cycles after the
fault (scattered while the filter settles) to the breaker opening.
Where the loop current falls under 2 % of its largest, after the
breaker opens, `impedance` gives no value.

## Files

| file | what it is |
|---|---|
| `sel421_ab_1705.cfg`, `.dat` | the first record (COMTRADE 1999, binary) |
| `sel421_ab_1752.cfg`, `.dat` | the second, 47 minutes later |
| `fig_time.json` | the figure in time: currents, \|Zab\|, the elements of both |
| `fig_rx.json` | the figure on the R-X plane |
| `run.sh` | every step, from `comtrader init` to the figures |
| `out/` | the figures, as PNG and PDF |
