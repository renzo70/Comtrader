# ATP's `.pl4` to COMTRADE

The ATP run of [`../3-pl4`](../3-pl4) (the IEEE PSRC 074 system with a
phase-a-to-ground fault), converted from its binary `.pl4` file to a
COMTRADE record that any relay test set or analysis tool reads, and checked
sample by sample.

```
./run.sh        # uses ../../build/comtrader, or $COMTRADER
```

![](out/report.png)

The converted record, read on its own: a `report` page of the BUS1
terminal, drawn from `out/psrc074.cfg` with no project and no `--freq`.

## The conversion

```
$ comtrader init
$ comtrader open ../3-pl4/psrc074.pl4 --as psrc
$ comtrader select psrc -a V_BUS3A,V_BUS3B,...      # every channel
$ comtrader export --comtrade out/psrc074 --freq 60
wrote out/psrc074.cfg + out/psrc074.dat (36 analog, 0 digital, float32)
```

The record is COMTRADE 2013 with float32 samples, the precision of the
`.pl4` file itself. A `.pl4` file does not record the system frequency and
a `.cfg` must, so it is given with `--freq`. For older tools,
`--rev 1999 --dat int16` writes the 1999 revision with 16-bit samples
(below, what that costs). The channels keep their `.pl4` names and units:

```
psrc074,ATP,2013
36,36A,0D
1,V_BUS1A,,,V,1,0,0,-199898,210475,1,1,P
...
36,I_L3RCTC_GND,,,A,1,0,0,-2,1,1,1,P
60
1
100000,15001
01/01/1970,00:00:00.000000
01/01/1970,00:00:00.000000
FLOAT32
1
0,0
0,0
```

A simulation has no date, so both timestamps are the epoch, in UTC.

## Checked

Read back and compared with the `.pl4` file, channel by channel:

```
$ comtrader open out/psrc074.cfg --as cmt
$ comtrader compare psrc cmt --ch all
I_L1F1A_L1F3A: scale=7240.77 max_diff=0 rms=0 @t=0 pass
I_L1F3A_FLT: scale=13421.6 max_diff=0 rms=0 @t=0 pass
...
V_L3RVTC: scale=89.5103 max_diff=0 rms=0 @t=0 pass
compare: psrc ~ cmt -> PASS (rtol 1e-06, atol 1e-12)
```

All 36 channels, 15 001 samples each, identical. The record now carries
the frequency, so its phasors need no `--freq`, and they are those of the
`.pl4` file:

```
$ comtrader phasor cmt.V_L3RVTA,I_L3RCTA_GND --at 0.05
cmt.I_L3RCTA_GND: 4.9111 A @ -40.98 deg (f=60)
cmt.V_L3RVTA: 58.021 V @ 31.91 deg (f=60)
```

## For older tools: 1999, 16 bits

The same run as COMTRADE 1999 with 16-bit integer samples, half the size
(1.2 MB against 2.3 MB). Each channel gets its own multiplier and offset in
the `.cfg`, so its 65 532 steps span its own range:

```
$ comtrader export --comtrade out/psrc074_1999 --freq 60 --rev 1999 --dat int16
wrote out/psrc074_1999.cfg + out/psrc074_1999.dat (36 analog, 0 digital, int16)
$ head -3 out/psrc074_1999.cfg
psrc074,ATP,1999
36,36A,0D
1,V_BUS1A,,,V,6.2621555595,5288.4609375,0,-32766,32766,1,1,P
```

That is no longer the `.pl4` sample by sample: each sample is within half
a step, 1/65 532 of the channel's peak. Within 1e-6 of the peak, as above,
every channel fails; within 2e-5, every channel passes:

```
$ comtrader open out/psrc074_1999.cfg --as c99
$ comtrader compare psrc c99 --ch all --rtol 2e-5
...
I_L1F3A_FLT: scale=13421.6 max_diff=0.178711 rms=0.0942835 @t=0.04372 pass
I_L3RCTA_GND: scale=8.94989 max_diff=0.000114441 rms=6.79898e-05 @t=0.03553 pass
V_BUS1A: scale=210474 max_diff=3.13281 rms=1.80908 @t=0.05058 pass
...
compare: psrc ~ c99 -> PASS (rtol 2e-05, atol 1e-12)
```

3.1 V in 210 kV, 0.18 A in 13.4 kA, 0.1 mA in the CT secondary's 8.9 A.
The phasors are those of the 2013 record, to every digit shown:

```
$ comtrader phasor c99.V_L3RVTA,I_L3RCTA_GND --at 0.05
c99.I_L3RCTA_GND: 4.9111 A @ -40.98 deg (f=60)
c99.V_L3RVTA: 58.021 V @ 31.91 deg (f=60)
```

## The record on its own

Any tool can now read the run as a fault record. `report` reads the `.cfg`
file directly, finds the fault and draws the page above:

```
$ comtrader report out/psrc074.cfg --v V_BUS1A,V_BUS1B,V_BUS1C --i I_BUS1A_L1F1A,I_BUS1B_L1F1B,I_BUS1C_L1F1C -o out/report.png
wrote out/report.png: psrc074: phase a to ground fault
```

The fault is phase a to ground, from 24.9 ms. The BUS1 phase-a pole stops
conducting at 64.3 ms, as `intervals` gives in [`../3-pl4`](../3-pl4):
39.4 ms, 2.4 cycles, after the onset. That current peaks at 7.24 kA and the
phase-a voltage falls to 0.63 of its value before the fault. The loop
impedance, 20.2 Ω at 78.5°, is phase a's V/I with no k0: the `.pl4` gives
no line data, and Comtrader does not know the circuit. The channels carry
`P`, so the ohms are primary.

## Files

| file | what it is |
|---|---|
| `run.sh` | every step: the conversion, the checks and the page |
| `out/psrc074.cfg`, `.dat` | the COMTRADE record, 2013, float32 |
| `out/psrc074_1999.cfg`, `.dat` | the same, 1999, int16 |
| `out/report.png`, `.pdf` | the report page of the BUS1 terminal |
