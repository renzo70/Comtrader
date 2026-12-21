# A SEL compressed event report (.CEV)

A SEL relay keeps each event in two forms: as COMTRADE, and in its own
compressed event report, the `.CEV`. The CEV holds what COMTRADE does
not: the relay's summary of the event (its type, the fault location, the
phasors it computed before the fault and in it), up to twenty analog
quantities of its own choosing, and its settings. Comtrader reads it as
it reads any record. This one is from an SEL-421 at 60 Hz, 8 samples a
cycle for 2 s; its date was set to 1 January 2000, its serial number to
zeros, and the time zone in its settings to 0.

```
./run.sh        # uses ../../build/comtrader, or $COMTRADER
```

![](out/sel421_er.png)

## Open it

```
$ comtrader open sel421_er.cev --as er
opened er: 14 analog, 172 digital, 961 samples @ 480 Hz
$ comtrader info er
...
start_time:        01/01/2000,16:53:32.139917
trigger_time:      01/01/2000,16:53:32.242000
event:             ER  (location $$$$.$$)
```

Every line of a CEV ends in a checksum (the byte sum of the line); `open`
checks them all, and the settings block too, and says so if one fails.
The file is read once into the project's store: from then on it is a
record like any other. The analog channels are the relay's filtered
samples (IA..IC, IG, VA..VC, VS1, VS2, V1MEM, FREQ) and the quantities
named by its ERAQ settings, here PMV04, PMV05 and PMV06. The 172 digital
channels are its Relay Word bits. The settings are kept as text, in
`.comtrader/signals/er/settings.txt`.

## What happened

```
$ comtrader soe er --summary
      t/s  ms→trig  first  changes  ends  channel
      0.1     -2.1  rise         8     0  er.FIDEN
 0.102083      0.0  rise         2     0  er.ER
 0.102083      0.0  rise         2     0  er.PSV01
 0.104167      2.1  rise         4     0  er.FSA
 0.108333      6.3  rise         8     0  er.PSV02
 0.614583    512.5  rise         4     0  er.FSC
 0.620833    518.8  rise         2     0  er.FSB
7 channels change, 30 changes
```

The relay detects a fault (FIDEN), selects phase a (FSA), and its
negative-sequence directional element reads forward (PSV02 = F32QG) 6.3
ms after the trigger. It stays forward for 506 ms, until the fault goes;
FSB and FSC flicker on what follows. The event was triggered by input
IN104 (PSV01 is its rising edge), at the same sample as the fault. The
settings say why: every protection element is off except the
directional one (E32 = Y, ORDER = Q), and the event is triggered by an
input. With a prefault current of exactly 2422 A in all three phases,
this is a relay on a test set, checking its 32Q element.

```
$ comtrader sequence --abc er.IA,IB,IC --at 0.4
er.IA,IB,IC at 0.4 s:
  positive: 2057.2 A @ -147.63 deg
  negative: 518.25 A @ -17.83 deg
  zero:     941.24 A @ -50.31 deg
  unbalance (negative/positive): 25.192 %
```

A zero sequence of 941 A: a fault from a to ground.

## The relay's numbers, checked

The relay computed, every sample, the three quantities its settings ask
for (`PMV04 := 3VA2YFM / 3IA2WFM`, `PMV05 := 3VA2YFA - 3IA2WFA`,
`PMV06 := PMV04 * SIN(PMV05)`): the negative-sequence impedance its 32Q
element works with, |Z2|, its angle and its reactance, in secondary
ohms. `impedance --loop 2` computes the same from the samples:

```
$ comtrader impedance --loop 2 --secondary --v er.VA,VB,VC --i er.IA,IB,IC
$ comtrader table er.PMV04,Z2_mag,PMV05,Z2_ang,PMV06,Z2_X --window 0.1,0.55 --dt 0.05 --transpose
ms→trig  er.PMV04  er.Z2_mag [ohm]  er.PMV05  er.Z2_ang [deg]  er.PMV06  er.Z2_X [ohm]
──────────────────────────────────────────────────────────────────────────────────────
   -2.1     2.037           0.6891     186.1           -148.2   -0.2159        -0.3627
   47.9     2.259            2.724     267.6           -85.51    -2.257         -2.715
   97.9     2.448            2.443     272.7           -91.96    -2.445         -2.442
  147.9       2.4            2.345     266.8           -91.52    -2.396         -2.345
  197.9     2.414            2.469     269.3           -90.46    -2.413         -2.468
  247.9     2.439            2.412     269.2           -91.48    -2.439         -2.411
  297.9     2.417            2.416     268.5           -91.11    -2.416         -2.416
  347.9     2.425            2.422       269           -91.02    -2.425         -2.421
  397.9     2.426            2.425     268.8           -91.14    -2.426         -2.425
  445.8     2.426            2.426     268.7           -91.26    -2.425         -2.425
```

Once the filters settle, the relay and Comtrader agree to the third
digit: Z2 = 2.42 Ω at −91.2° (268.8° is the same angle). In the first
cycles they differ, as two filters on a transient do: the relay works on
its own samples, at a higher rate than the 8 a cycle the CEV keeps.

Its 32Q element measures Z2 along the angle of the line (Z1ANG = 70.12°):
2.42 · cos(−91.2° − 70.12°) = −2.29 Ω. Under the forward threshold Z2F =
0.00 Ω, so forward: F32QG, as the relay said.

The summary on top of the page sets the relay's own numbers (left) beside
the same ones taken from the samples (middle). The CEV gives peak
values, so the computed ones are RMS × √2. Before the fault they agree
exactly: 3426 A and 451 kV. At the row the relay marks as the fault, one
cycle after it began, they differ by up to 22 % (V2), for the same reason.

## As COMTRADE

```
$ comtrader select er -a IA,IB,IC,IG,VA,VB,VC,V1MEM,FREQ,PMV04,PMV05,PMV06 -d FIDEN,FSA,FSB,FSC,ER,PSV01,PSV02,PSV03
$ comtrader export --comtrade out/sel421_er --freq 60
wrote out/sel421_er.cfg + out/sel421_er.dat (12 analog, 8 digital, float32)
$ comtrader open out/sel421_er.cfg --as cmt
$ comtrader compare er cmt --ch all
...
compare: er ~ cmt -> PASS (rtol 1e-06, atol 1e-12)
```

The relay's own quantities go into the COMTRADE file too, as channels;
read back, every sample is the same.

## Files

| file | what it is |
|---|---|
| `sel421_er.cev` | the event, as the relay wrote it (anonymized) |
| `report.json` | the report page |
| `run.sh` | every step, from `comtrader init` to the COMTRADE file |
| `out/` | the page (PNG, PDF) and the event as COMTRADE (`sel421_er.cfg`, `.dat`) |
