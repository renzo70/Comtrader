# ATP's `.pl4` to COMTRADE

The ATP run of [`../2-pl4`](../2-pl4) (the IEEE PSRC 074 system with a
phase-a-to-ground fault), converted from its binary `.pl4` file to a
COMTRADE record that any relay test set or analysis tool reads, and checked
sample by sample.

```
./run.sh        # uses ../../build/comtrader, or $COMTRADER
```

## The conversion

```
$ comtrader init
$ comtrader open ../2-pl4/psrc074.pl4 --as psrc
$ comtrader select psrc -a V_BUS3A,V_BUS3B,...      # every channel
$ comtrader export --comtrade out/psrc074 --freq 60
wrote out/psrc074.cfg + out/psrc074.dat (16 analog, 0 digital, float32)
```

The record is COMTRADE 2013 with float32 samples, the precision of the
`.pl4` file itself. A `.pl4` file does not record the system frequency and
a `.cfg` must, so it is given with `--freq`. For older tools,
`--rev 1999 --dat int16` writes the 1999 revision with 16-bit samples.
The channels keep their `.pl4` names and units:

```
psrc074,ATP,2013
16,16A,0D
1,V_BUS3A,,,V,1,0,0,-176457,176448,1,1,P
...
16,I_L3RCTC_GND,,,A,1,0,0,-2,1,1,1,P
60
1
100000,15001
01/01/1970,00:00:00.000000
01/01/1970,00:00:00.000000
FLOAT32
1
```

A simulation has no date, so both timestamps are the epoch.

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

All 16 channels, 15 001 samples each, identical. The record now carries
the frequency, so its phasors need no `--freq`, and they are those of the
`.pl4` file:

```
$ comtrader phasor cmt.V_L3RVTA,I_L3RCTA_GND --at 0.05
cmt.I_L3RCTA_GND: 4.91111 A @ -40.9846 deg (f=60)
cmt.V_L3RVTA: 58.021 V @ 31.9142 deg (f=60)
```

## Files

| file | what it is |
|---|---|
| `run.sh` | every step: the conversion and the check |
| `out/psrc074.cfg`, `.dat` | the COMTRADE record |
