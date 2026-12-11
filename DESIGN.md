# Comtrader — Diseño

Rediseño de Comtrader con filosofía **Linux/UNIX tipo git**: sin modo interactivo
(shell/REPL), estado de proyecto persistido en disco, comandos one-shot que componen
con el resto del sistema y están pensados para que un agente (p.ej. Claude Code) los
maneje de forma natural.

Este documento es la fuente de verdad del diseño. Marca con **[abierto]** las decisiones
de dominio aún por discutir y con **[fase futura]** lo diferido.

---

## 1. Visión y filosofía

- **Sin estado en proceso.** No hay shell ni REPL. Cada invocación es un proceso corto que
  lee el estado, opera y lo reescribe. Igual que `git`.
- **El estado vive en `.comtrader/`** (análogo a `.git/`), descubierto subiendo el árbol de
  directorios. Override con `COMTRADER_DIR`.
- **Determinista.** El proyecto se reconstruye reejecutando la secuencia de comandos
  (`history`). El estado materializado (`session.json`, store de señales) es un cache.
- **Cintura estrecha.** Muchos lectores → un modelo canónico en disco → muchos escritores.
  El plotter es *otro consumidor* del modelo canónico.
- **Componible.** `--json` en stdout, diagnósticos en stderr, exit codes; encaja con
  `jq`/`xargs`/`awk`/`tee` y con el globbing del shell (`comtrader open folder/*.cfg`).
- **Agent-first.** El mismo binario sirve al humano (salida texto) y al agente (`--json`).
  Se eliminan los modos `agent` y `shell` de la 0.1.

---

## 2. Modelo conceptual

El estado en disco tiene **tres capas bien diferenciadas**:

| Capa | Archivo(s) | Naturaleza | git real |
|---|---|---|---|
| **Datos** | `.comtrader/` (store, `session.json`) | derivado / efímero | gitignored |
| **Receta** | `.comtrader/history` | comandos replayables (determinista) | gitignored (o versionable) |
| **Hallazgos** | `findings.jsonl`, `templates/`, `report.*` | autoría / resultados | **versionado** |

Y tres niveles de "cosas":

| Nivel | Qué es | Dónde | Persistencia |
|---|---|---|---|
| **Proyecto / sesión** | Records, selección, alineación, ventana | `.comtrader/` | Automático, cada comando |
| **Registros fuente** | Los `.cfg/.dat` originales (`.pl4`, etc.) | Donde estén | No se tocan; se referencian |
| **Export** | Entregable para otros programas | `.pkg`, `.csv`, `.mat`, COMTRADE | Solo al pedir `export` |

- **Exportar ≠ guardar el proyecto.** Exportar saca datos a un formato consumible por otro
  programa (una vía). Guardar es implícito: el estado siempre está actualizado en `.comtrader/`.
- **No hay comando "save".** "Abrir" = correr cualquier comando dentro del directorio.
  "Continuar" = seguir emitiendo comandos.
- **Un proyecto usa 1 o más registros**: compara, alinea, plotea y analiza secuencia de eventos.

---

## 3. Arquitectura: cintura estrecha

```
LECTORES                     STORE CANÓNICO                       ESCRITORES
ComtradeReader ─┐      signals/<rec>/<CH>.f32|.f64 (físico)   ┌─ ComtradeWriter
Pl4Reader      ─┼──▶   signals/<rec>/digital.json            ├─ CsvWriter
(futuros...)   ─┘      signals/<rec>/meta.json                ├─ MatWriter
                       + session.json (selección/alineación)  └─ Pl4Writer [fase futura]
                                   │
                                   ▼
                     Plot / Report (Cairo) ── consumidores del store
```

- Los lectores mapean su formato nativo al store canónico; los escritores construyen el
  formato destino desde el store.
- El plotter lee del store; no conoce COMTRADE. Plotear PL4/derivadas sale gratis.
- **COMTRADE es bidireccional**: el round-trip "leo COMTRADE → agrego señales → escribo
  COMTRADE" es `open` → `derive`/`import` → `export --comtrade`.

---

## 4. Layout en disco

```
proyecto/                      # repo git real (git init aquí)
├── .git/                      # git real (historial, ramas, compartir)
├── .comtrader/                # maquinaria efímera, gitignored
│   ├── session.json           # index: records, selección, alineación, ventana (cache)
│   ├── history                # log replayable de comandos mutadores (fuente de verdad)
│   ├── lock                   # lock de escritura (concurrencia)
│   └── signals/               # store canónico
│       └── <record>/
│           ├── <CH>.f32        # analógica: float32 LE, unidades físicas, headerless
│           ├── <CH>.f64        # variante float64 (derivadas / precisión)
│           ├── time.f64        # vector de tiempo explícito (solo fuentes irregulares)
│           ├── digital.json    # digitales: estado inicial + transiciones
│           └── meta.json       # metadata del registro (incl. passthrough COMTRADE)
├── findings.jsonl             # hallazgos/resultados (autoría) — VERSIONADO
├── templates/                 # plantillas de plot/report (JSON) — VERSIONADO
└── report.pdf / report.md     # entregables generados
```

`.comtrader/` se trata como `.git/`: gitignored. Lo que es **autoría** (findings, plantillas,
reportes) vive en la raíz y **sí** se versiona con git real.

---

## 5. Formatos intermedios

### 5.1 Señales analógicas — `.f32` / `.f64`

- **Headerless**: array puro, sin cabecera. `np.fromfile("IW.f32", "<f4")`.
- **Little-endian** fijo (`<f4` / `<f8`).
- **Unidades físicas** (ya escaladas por `a·raw + b` del `.cfg`).
- **La extensión codifica el dtype**: `.f32` (default), `.f64` (derivadas / análisis sensible).
  `meta.json` registra el `dtype` explícito.
- **Canal completo**: el archivo guarda todo el registro; la ventana se aplica río abajo
  (plot/export). Cambiar la ventana no re-extrae.

### 5.2 Digitales — `digital.json`

Estado inicial + transiciones. Tiempos en segundos locales del registro.

```json
{
  "TRIP": { "initial": 1, "transitions": [[0.100, 0], [0.200, 1]] },
  "52A":  { "initial": 0, "transitions": [[0.105, 1]] }
}
```

Cada par es `[t_local, nuevo_estado]`. La SOE sale de fusionar estas listas.

### 5.3 Metadata — `meta.json` (un archivo por registro)

Es **el contrato** del que dependen todos los lectores, escritores y el plotter. Incluye el
**passthrough COMTRADE completo** por canal para round-trip sin pérdida.

```json
{
  "format": "comtrader-meta",
  "version": 1,
  "record": "relayA",
  "source": {
    "format": "comtrade", "revision": "1999",
    "cfg": "files/HR_10480.CFG", "dat": "files/HR_10480.DAT",
    "checksum": { "cfg": "sha256:…", "dat": "sha256:…" }
  },
  "station": "HR", "device": "SEL-411L", "line_frequency": 60,
  "samples": 1000,
  "time": { "type": "uniform", "start": 0.0, "step": 0.0005, "samples": 1000, "unit": "s" },
  "timestamps": {
    "first_sample": "2023-05-09T14:30:00.000000",
    "trigger":      "2023-05-09T14:30:00.250000"
  },
  "alignment": { "mode": "abs-time", "offset": 0.0 },
  "roles": { "V.A": "VAY", "V.B": "VBY", "V.C": "VCY", "I.A": "IAW", "I.B": "IBW", "I.C": "ICW" },

  "analog": {
    "VAY": {
      "file": "VAY.f32", "dtype": "<f4", "samples": 1000, "unit": "kV",
      "stats": { "min": -225.513, "max": 285.917, "mean": 3.958, "abs_max": 285.917 },
      "comtrade": {
        "an": 1, "ph": "A", "ccbm": "", "uu": "kV",
        "a": 0.01, "b": 0.0, "skew": 0.0,
        "min_raw": -32768, "max_raw": 32767,
        "primary": 1.0, "secondary": 1.0, "ps": "P"
      }
    }
  },

  "derived": {
    "P": {
      "file": "P.f64", "dtype": "<f8", "samples": 1000, "unit": "W",
      "expr": "VAY * IAW", "derived_from": ["VAY", "IAW"],
      "producer": "python:postprocess.py", "checksum": "sha256:…"
    }
  },

  "digital": {
    "file": "digital.json",
    "channels": {
      "TRIP": { "comtrade": { "dn": 1, "ph": "", "ccbm": "", "y": 0 } }
    }
  }
}
```

Reglas:

- **Llaves por nombre original verbatim** (espacios incluidos). El nombre real nunca se pierde.
- **`file` saneado**: caracteres fuera de `[A-Za-z0-9._-]` → `_`; colisiones con sufijo
  `~2`, `~3`. (Los nombres COMTRADE admiten espacios; nunca comas, que son el delimitador.)
- **`analog` vs `derived`**: las crudas llevan bloque `comtrade` (passthrough); las derivadas
  llevan `expr`/`derived_from`/`producer`/`checksum` (procedencia y frontera de reproducibilidad).
- **`digital.channels[].comtrade.y`** guarda el estado normal (para reescribir COMTRADE).
- **`roles`**: mapeo de roles canónicos → canal, para plantillas cross-vendor (§15).
  Auto-detectable desde `ph` + unidades; override manual con `comtrader map`.
- **Modelo de tiempo** (`time.type`): `uniform` (start/step/samples) · `multirate`
  (`segments:[{start_sample,rate}]`, COMTRADE `nrates>1`) · `explicit` (`file:"time.f64"`).
- **`source.checksum`** detecta "el `.dat` cambió bajo tus pies".
- **`groups`** (aditivo, 2026-11-30; lo escribe CTP): los canales como unidades del
  circuito -- una barra (sus conductores), un elemento repetido por fase (un interruptor
  trifásico), los conductores de un elemento multiconductor. Llave como la de los canales
  (la magnitud, luego el grupo); miembros por nombre:
  ```json
  "groups": {
    "V:Foz500": { "of": "bus", "set": "ac3",
                  "channels": { "a": "V:Foz500.a", "b": "V:Foz500.b", "c": "V:Foz500.c" } },
    "I:BFoz":   { "of": "element", "set": "ac3",
                  "channels": { "a": "I:BFoz.a", "b": "I:BFoz.b", "c": "I:BFoz.c" } },
    "I:T23":    { "of": "conductors", "set": "",
                  "channels": { "0": "I:T23#0", "1": "I:T23#1" } }
  }
  ```
  Cada canal de un grupo lleva además, en su bloque `comtrade`, `ph` (la fase: `A`/`B`/`C`
  para `ac3`, el miembro tal cual para otros conjuntos) y `ccbm` (el grupo: la barra o el
  equipo) -- los campos propios de COMTRADE, así que `roles` y el writer COMTRADE los
  aprovechan sin más. Los archivos siguen siendo uno por canal (lectura selectiva,
  direccionamiento `REC.CH`): el grupo es metadata, no layout. Sin `groups` (un registro
  COMTRADE, un `.pl4`), nada cambia.

### 5.4 Estado de sesión — `session.json` (el index)

```json
{
  "format": "comtrader-session", "version": 1,
  "records": {
    "relayA": { "stem": "files/HR_10480", "meta": "signals/relayA/meta.json" },
    "relayB": { "stem": "files/SEL_311",  "meta": "signals/relayB/meta.json" }
  },
  "active": "relayA",
  "alignment": {
    "mode": "abs-time", "project_t0": "2023-05-09T14:30:00.000000",
    "offsets": { "relayA": 0.0, "relayB": 0.0021 }
  },
  "selection": {
    "channels": ["relayA:VAY", "relayA:IAW"],
    "digital":  ["relayA:TRIP"],
    "derived":  ["relayA:P"],
    "window":   [0.0, 0.5]
  }
}
```

Solo refs + estado liviano. **Las muestras nunca viven aquí**. La `window` está en tiempo de
proyecto. Es cache: si se pierde, se reconstruye con `comtrader replay` desde `history`.

### 5.5 Log de comandos — `history`

Texto plano, una línea por comando **mutador** (`open`, `select`, `window`, `align`,
`derive`, `import`, `rm`, `map`). Las consultas y salidas no se loguean. Es la receta
reproducible y la unidad portable del proyecto.

```
open files/HR_10480.CFG --as relayA
select relayA -a VAY,VBY,VCY,IAW,IBW,ICW -d TRIP
import relayA P.f64 --as P --expr "VAY*IAW" --from VAY,IAW --unit W
```

---

## 6. Determinismo y reproducibilidad

- Comandos = función pura de (estado + inputs). Reejecutar `history` reconstruye el proyecto.
- Frontera: las **derivadas importadas** vienen de programas externos; su `meta` guarda
  `expr`/`producer`/`checksum`. Reproducir el proyecto completo requiere el script externo
  junto al `history`.
- `source.checksum` avisa si un registro fuente cambió.
- Versionado/compartir se delega a **git real** sobre `history` + findings + plantillas +
  exports. No reimplementamos almacén de objetos ni historial.

---

## 7. Multi-registro: alineación y SOE

Preprocesadas las analógicas (`.f32`) y digitales (`digital.json`), solo falta una **referencia
de tiempo común**. El `.cfg` trae timestamps absolutos.

```
project_t0  = timestamp absoluto más temprano entre los registros
offset[rec] = t_primera_muestra_abs[rec] − project_t0          # segundos
analógica:  t_proj[i] = offset[rec] + i / sample_rate[rec]
digital:    t_proj    = offset[rec] + t_local
```

Modos: **`abs-time`** (timestamps del `.cfg`; relojes GPS/IRIG-B) · **`trigger`**
(`offset = t_trigger_abs − project_trigger`) · **`manual`** (offset explícito o flanco común).

**Tasa por registro**: cada `.f32` a su tasa nativa; `t_proj` la usa por registro. No hay que
resamplear para superponer ni para la SOE. Resamplear solo para aritmética elemento-a-elemento
entre registros de distinta tasa → `resample` **[fase futura]**.

**Mediciones en `t_proj`** (corregido 2026-12-09): `phasor --at`, `sequence`, `power`,
`impedance`, `stats` y `compare` leen cada columna ya desplazada por el offset de su registro,
como `plot` y `table`; `--at` y `--window` son el mismo instante en todos los registros. Las
series derivadas se guardan en el tiempo propio del registro (quien las lee suma el offset).
`compare` empareja muestras solo en el tramo que los dos registros comparten.

**SOE**: merge-sort de transiciones por `t_proj`. `soe --first`, `--window a,b`, `--ch ...`.
Lee **todos** los digitales del registro, seleccionados o no (2026-12-09): con cientos de
canales, elegir antes de ver qué cambió hace perder eventos. `soe --summary` da una línea por
canal que cambia (primer cambio, cuántos, estado inicial → final), en orden del primer cambio.
`events`, `timing`, `table` y `plot` toman cualquier digital igual. Para un COMTRADE se leen del
`.dat` una vez y quedan en `signals/<rec>/digital_all.json` (se renueva si el `.dat` cambia);
un store ya trae su `digital.json` completo. `select -d` queda para lo que se exporta.

**[abierto]** Alcance de eventos SOE: por ahora cambios digitales; umbrales analógicos y
anotaciones manuales quedan como extensión.

---

## 8. CLI (porcelain estilo git)

### Mutadores (se loguean en `history`)

```
comtrader init                                   # crea .comtrader/
comtrader open FILE [--as ALIAS]                 # registra record (lee .cfg, descubre hermanos)
comtrader open folder/*.cfg                       # bulk: el shell expande; alias por stem
comtrader select [REC] -a A,B,C -d X,Y [--dtype f32|f64]   # materializa .f32 (staging)
comtrader window START,END [--ref start|trigger] # ventana de proyecto
comtrader align --by abs-time|trigger | --set REC +OFFSET
comtrader derive REC NAME "EXPR"                  # derivada calculada internamente
comtrader import REC FILE --as NAME --expr E --from A,B --unit U   # derivada externa (.f32/.f64)
comtrader map REC ROLE=CH ...                     # mapeo de roles (override de auto-detección)
comtrader rm ALIAS|REC.CH                          # quita record o señal
comtrader replay                                  # reconstruye session.json desde history
```

### Consultas (read-only)

```
comtrader status                                 # records, alineación, selección, ventana
comtrader info [REC]                              # cabecera del registro
comtrader channels [REC] [analog|digital]        # catálogo de canales
comtrader events [--ch ...]                       # transiciones digitales (por registro)
comtrader soe [--summary] [--first] [--limit N] [--window a,b] [--ch ...]   # secuencia fusionada y ordenada
```

### Herramientas de medición (built-in) — ver §9

```
comtrader stats REC.CH... [--window a,b] [--metric ...] [--save]
comtrader phasor REC.CH... [--at t] [--freq f0] [--harmonic h] [--save]
comtrader freq REC.CH [--window a,b] [--save]
comtrader timing REC.D... [--ref start|trigger|fault] [--save]
comtrader interval REC.EVENT_A REC.EVENT_B [--save]
comtrader compare RECA RECB [--ch A,B|all] [--window a,b] [--rtol R] [--atol A] [--save]
comtrader sequence --abc VA,VB,VC [--at t] [--freq f0] [--harmonic h] [--save]
comtrader power --v VA,VB,VC --i IA,IB,IC [--save]
```

### Salidas

```
comtrader samples [--ch ...] [--window a,b] [-o FILE.csv]
comtrader export --csv DIR | --mat FILE | --comtrade PREFIX [--rev 2013|1999] [--dat float32|int16|ascii]
comtrader export --pkg DIR
comtrader note "texto" [--refs f2,f3]            # conclusión libre → findings.jsonl
comtrader plot REC.A,B REC.C ... [--digital REC.D] [-o FILE.pdf|png|svg]   # auto-layout
comtrader plot --spec FILE.json                   # layout manual preciso
comtrader report ...                              # ver §15
comtrader view [--watch]                          # viewer Cairo read-only, reactivo al estado
```

### Referencias a canales: `REC.CH`

Un canal se nombra **registro punto canal**, `r.VA`, como las rutas objeto.miembro: el
registro es el objeto y el canal su miembro. Un canal suelto (`VA`) es del
registro activo; en una lista `r.VA,VB,VC` los sueltos heredan el último registro nombrado.
El nombre del canal puede llevar puntos y dos puntos (`V:B1.a`), así
que lo que va antes del primer separador es un registro solo si existe uno con ese nombre
(`i3.V:B1.a`). Por eso un alias de registro no lleva `.`, `:` ni `,`: `open --as` los
rechaza y el alias por defecto (el nombre del archivo) los cambia por `_`. La forma antigua
`r:VA` se sigue leyendo (specs de figuras, sesiones y `history` existentes); lo que Comtrader
escribe usa `r.VA`.

### Formas duales

- **Con proyecto**: `comtrader info` usa el record activo del index.
- **Stateless** (sin `init`): `comtrader info FILE.cfg`, `comtrader info folder/*.cfg --json`
  (JSON-lines, pipeable). Mismo `Session` con index en blanco no persistido.

---

## 9. Herramientas de medición (built-in)

Principio: comtrader expone un conjunto **pequeño, fijo, barato y estándar**. Lo custom o caro
va a Python/Octave/MATLAB vía export. Todas respetan la ventana activa, emiten JSON, son
read-only y aceptan `--save` (§10).

**Tier 1 — escalares por señal:**
- `stats` — `min, max, mean, rms, abs_max, p2p, argmax_t, argmin_t` (tiempos en t de proyecto).
- `phasor` — magnitud y ángulo del fundamental (DFT de 1 ciclo); `--at t`, `--harmonic h`
  (ventana de ciclos enteros de la fundamental). La frecuencia es la del registro (`line_frequency`) o `--freq`;
  sin ninguna de las dos es un error, no 50 Hz.
- `freq` — frecuencia medida (cruces por cero / DFT).
- `timing` — por digital: `first_rising/falling`, nº de cambios, ancho de pulso, tiempo activo.
- `interval` — Δt entre dos eventos (p.ej. inception → trip: tiempo de operación).
- `compare` — comparación numérica entre dos records con veredicto
  (acordado con CTP `docs/agent-workflow.md` §4, 2026-07-22): por canal
  `scale, max|diff|, rms, argmax_t` y verdict pass/fail contra
  `--rtol/--atol`; respeta la ventana activa (o `--window`); `--save`
  emite un finding por canal (kind `comparison`) más el veredicto
  global; exit 0 pass / 1 fail (CI y agentes lo usan directo). Sustituye
  al `compare_bin.py` del arnés de CTP para trabajo de estudio:
  comparar es una MEDICIÓN. `comtrader compare RECA RECB [--ch A,B|all]
  [--window a,b] [--rtol R] [--atol A] [--save]`.

**Tier 2 — basados en grupo trifásico (alto valor; el agente nombra el grupo):**
- `sequence` — componentes simétricas `V0/V1/V2` (o `I0/I1/I2`) desde un grupo `--abc`.
- `power` — `P/Q/S` por fase y trifásica desde fasores de `--v`/`--i`.
- `impedance` (2026-12-09) — impedancia aparente de un lazo como la mide un elemento de
  distancia: `--loop ab|bc|ca` (Va−Vb)/(Ia−Ib), `ag|bg|cg` Va/(Ia + k0·IR) con `--k0 MAG,DEG`;
  ohmios primarios, filtro coseno (o Fourier). `--at t` da un valor; si no, una serie cada
  `--stride` ciclos, `<P>_R, <P>_X, <P>_mag, <P>_ang` (P = `Zab`), para el tiempo o el plano R–X.
  Sin valor donde la corriente del lazo cae bajo el 2 % de su máximo (interruptor abierto).
  `--mho ANG` da en su lugar la distancia `m` de un elemento mho (como la compara un SEL con
  sus alcances): m = Re(V·conj(Vp)) / Re(1∠ANG·I·conj(Vp)), Vp = memoria de V1 girada al
  lazo (constante `--memory`, 16 ciclos por defecto); m > 0 adelante, m < 0 atrás. Una serie,
  `m<LAZO>` (mAB). `--secondary` pasa a ohmios secundarios con las razones del cfg. Los m que
  el relé guarda (en su .CEV) no vienen en el COMTRADE: estos se calculan.
- Alinear registros de equipos y relojes distintos (2026-12-09):
  `align --by onset --ch REC.CH,...` pone en t = 0 el primer instante en que x(n) − x(n−ciclo)
  sale del ruido previo y se queda afuera (tres muestras sobre 4× el ruido del primer ciclo);
  sin un ciclo limpio previo usa el nivel de la señal (sirve para una corriente residual).
  Con la corriente residual ambos extremos ven el mismo comienzo aunque la falla empiece chica.
  `align --by wave --ch REF.CH,REC.CH,...` afina cada registro por correlación con REF
  (misma magnitud, misma barra) dentro de ±½ ciclo. `align --set REC --clock REF`: mismo reloj
  que REF (dos registros de un relé).
- El marco de los fasores gira con el tiempo del proyecto, no con las muestras del registro:
  dos registros alineados dan fasores comparables (antes sólo dentro de un registro).
- `impedance --z1 MAG,DEG --z0 MAG,DEG` (2026-12-11): k0 = (Z0 − Z1)/(3 Z1) desde la línea,
  como lo toma `locate` (la razón no cambia entre ohmios primarios y secundarios).
- **Formas en el plano R–X** (spec, por eje, `"shapes"`): `{"line": "MAG,DEG"}` la línea desde el
  origen; `{"on": "MAG,DEG", "m": M}` un punto a m veces ella, con `"m"` un número o
  `{"json": F, "path": P}` (lo que escribió `locate --json`); `"ratios": "CTR,PTR"` pasa los
  ajustes del relé (ohmios secundarios) a primarios. La trayectoria del lazo, la línea y dónde
  pone la falla cada método, sin un número escrito a mano.
- `look [REC ...] [-o FILE.png] [--window a,b]` (2026-12-11): el primer vistazo, sin spec. Cada
  canal analógico que no es plano, un eje por bahía y magnitud (lo antes de la última palabra:
  "B VA" → bahía B; un nombre ATP `V_BUS3A` → BUS3, `I_BUS1A_L1F1A` → BUS1-L1F1), color por fase;
  los canales sin nombre (A4) al final; los digitales que cambian, por su primer cambio. Escribe
  el spec junto a la página (FILE.json) para empezar una propia. No toca la selección.
- `intervals REC.CH --above X [--as NAME]` (2026-12-09): dónde fluye una corriente; cada tramo
  empieza y termina en el cruce por cero (o donde pasa la mitad del nivel, si llega antes:
  el cebado de un arco). Con `--as` queda como digital del registro en
  `derived_digital.json`, que `allDigitals` junta con los registrados (soe, table, plot).
- `align` dice qué leía cada reloj en t = 0 y su error contra el primer registro del último
  `--by onset`. `info` muestra el HDR de un .cff. `locate --ratios CTR,PTR`: Z en ohm
  secundarios. Facts: `"first"` con `"after"` y `"edge": "fall"`.
- `locate` (2026-12-09): un extremo (reactancia, Takagi, polarizado por I2 o I0) y dos
  extremos (secuencia negativa por módulos, sin sincronismo; y sincronizado, con registros
  alineados). Z1/Z0 de toda la línea en ohm primarios.
- CFF (2026-12-09): `export [REC] --cff X.cff [--dat int16|float32] [--hdr TEXTO]` escribe
  el archivo único de C37.111-2013 (secciones CFG, INF, HDR, `DAT BINARY|FLOAT32: n`);
  `open X.cff` lo parte en `source.cfg/.dat/.hdr` dentro del store y lo lee como COMTRADE.
  `select -a all -d all` toma todo el catálogo en el orden del registro.
- Tiempo de una muestra (2026-12-09): con una sola tasa no nula, la muestra n está en n/samp
  (C37.111); el sello del .dat queda de respaldo. Un registrador que trunca sus sellos
  (347 µs por 347,2) corría los digitales hasta 2,4 muestras respecto de los analógicos.
  El texto .dat→store y meta.json guardan todos los dígitos (antes 6: un float32 perdía
  precisión, un factor `a` de 0,00883883 volvía como 0,008839 y una transición caía una
  muestra tarde).
- Fechas de un cfg (2026-12-09): COMTRADE 1991 escribe `mm/dd/yy`, 1999/2013 `dd/mm/yyyy`.
  `open` guarda `timestamps.first_sample/trigger` siempre como `dd/mm/yyyy` (decide la
  revisión, salvo que un campo > 12 diga cuál es el mes; año de dos dígitos: 19yy desde 70,
  20yy antes) y conserva el original en `*_cfg`. Antes, una fecha 1991 con día > 12 caía en
  otro año al alinear por tiempo absoluto.
- `open` de un `.CEV` de SEL (2026-12-09): se lee una vez a un store (columnas, digital.json,
  meta.json con `source.format = "sel-cev"`), como un store de CTP; todo lo demás no cambia.
  Verifica la suma de cada línea (y del bloque de ajustes, con sus CRLF). Guarda en
  `meta.cev` el resumen del relé (EVENT, LOCATION, fasores *_PF y de falla, en pico), las
  ANAnn con el nombre de su ERAQnn, los Relay Word bits en orden MSB primero ("*" = sin uso),
  y los ajustes en `settings.txt`. fs = NFREQ × SAM/CYC_A; la hora del CEV es la del trigger
  (la fila ">"). `impedance --loop 1|2|0`: impedancia de secuencia Vk/Ik.
- `plot`, página de reporte (2026-12-09): `"facts"` = bloque "CLAVE : valor" en columnas bajo
  la cabecera, medido de los registros (fasor de un ciclo, muestra de una serie, primer
  flanco de un binario, en un instante o en el primer flanco de otro binario); `"spans": true`
  en un eje digital escribe a la derecha los intervalos activos de cada fila (":102-220");
  `"bands"` con `"label"` nombra el alcance a la derecha del eje; `--record REC` dice de qué
  registro son los canales sin registro, así un spec dibuja cualquier registro.

**Tier 3 — diferido a externo / [fase futura]:** THD/armónicos completos, características
de zona (mho, cuadrilateral) sobre el plano R–X, cálculos específicos de relé.

Ejemplo:
```
$ comtrader stats relayA:IAW --metric abs_max,argmax_t --json
{"ok":true,"relayA:IAW":{"abs_max":2174.76,"unit":"A","argmax_t":0.0123}}
```

---

## 10. Findings — el formato de interacción con el agente

Capa de **autoría/resultados** que hace que el diálogo acumule a través de los turnos. Es
distinta de `history` (comandos replayables) y del store (datos): son mediciones y conclusiones.

- **El mecanismo base es UNIX**: stdout muestra al humano; `tee`/`>`/`>>` capturan; `jq`
  consulta. No se construye un "findings engine".
- **El entregable es la convención**: un log **append-only en JSONL** en la raíz del proyecto,
  `findings.jsonl` (autoría → versionado en git).

```jsonl
{"id":"f1","kind":"measurement","subject":"relayA:IAW","metric":"abs_max","value":2174.76,"unit":"A","window":[0,0.5],"source":"comtrader stats","note":"Pico de corriente fase A"}
{"id":"f2","kind":"event","subject":"relayA:TRIP","t":0.0,"value":"rising","source":"comtrader soe"}
{"id":"f3","kind":"external","subject":"sequence","value":{"V1":0.31,"V2":0.12,"V0":0.08},"unit":"pu","artifact":"work/seq.csv","checksum":"sha256:…","source":"python:postprocess.py"}
{"id":"f4","kind":"conclusion","value":"Falla B-C-tierra despejada en 34.5 ms","refs":["f2","f3"],"source":"agent"}
```

- `kind`: `measurement` (built-in) · `event` · `external` (resultado de Python, con `artifact`)
  · `conclusion` (razonamiento del agente, con `refs`). Cada entrada lleva `source` y opcional `note`.
- **Dos conveniencias delgadas** (lo único que el shell puro no da bien):
  - **`--save [FILE]`** en las herramientas de medición: desacopla representaciones — stdout
    sigue siendo texto bonito para el humano, y la entrada *estructurada* va al `.jsonl` para
    el agente, en una sola orden. Default `findings.jsonl`.
  - **`comtrader note "..." [--refs ...]`**: formateador para conclusiones de texto libre (lo
    que no es salida de ningún comando).
- **Sin comando `findings`**: `jq` sobre el `.jsonl` es la consulta.
- **Contexto compartido**: un agente fresco —o el humano mañana— lee `findings.jsonl` y sabe
  qué se concluyó, con qué evidencia (`refs`) y de dónde (`source`/`artifact`). Sobrevive
  reinicios del agente y al límite de contexto.

---

## 11. Contrato `--json`

- **stdout**: JSON de resultado. **stderr**: diagnósticos. **exit code**: `0` ok, `2` error.
- Respuesta siempre con `"ok": true|false`. En error: `{"ok":false,"error":"...","cmd":"..."}`.
- Los comandos que materializan señales devuelven los **paths** del store + `dtype`/`samples`/`unit`.
- `comtrader help --json` lista comandos y flags (descubribilidad para el agente).
- Selección por nombre (comillas si hay espacios), índice (`--an 1,3`) o patrón (`--match "V*"`).

```
$ comtrader select relayA -a VAY,IAW -d TRIP --json
{"ok":true,
 "signals":{
   "VAY":{"file":".comtrader/signals/relayA/VAY.f32","dtype":"<f4","unit":"kV","samples":1000},
   "IAW":{"file":".comtrader/signals/relayA/IAW.f32","dtype":"<f4","unit":"A","samples":1000}},
 "digital":".comtrader/signals/relayA/digital.json"}
```

---

## 12. Interacción con agentes (Claude Code)

- **Cada tool-call de Bash = un comando.** El estado vive en `.comtrader/`; no hay proceso
  persistente. Por eso se eliminan los modos `agent`/`shell` de 0.1.
- **Análisis iterativo, no de una sola dirección.** El agente carga y alinea una vez; cada
  pregunta posterior ("¿qué pasó primero?", "tiempos de TRIP", "stats de IAW") es una *lectura*
  instantánea contra el proyecto. El `.comtrader/` + `findings.jsonl` son el contexto compartido
  a través de todos los turnos.
- **Interop por archivos planos**: el cálculo arbitrario (FFT, secuencia, impedancia) se delega
  a NumPy vía `.f32/.f64` y se reincorpora con `import`. El escape hatch es el sistema de archivos.
- **`history` y `findings.jsonl` auditables**: un agente entiende un proyecto que no creó él,
  lo replayea o lo comparte.

---

## 13. Composición UNIX

```
comtrader open event_42/*.cfg                                  # globbing → proyecto multi-registro
comtrader info event_42/*.cfg --json | jq -s 'sort_by(.trigger_time)|.[0]'   # el que disparó primero
comtrader soe --json | jq '.events[] | select(.channel=="TRIP")'             # solo TRIP
comtrader stats relayA:IAW --metric abs_max --json | tee -a findings.jsonl    # mostrar y capturar
ls *.cfg | xargs -n1 comtrader info --json
```

---

## 14. Ploteo

- **Motor separado como módulo/biblioteca** que solo conoce el store canónico (desacoplado de
  COMTRADE). **Un solo binario** de cara al usuario: `comtrader plot` (modelo git). Plotear con
  contexto del proyecto (alineación, selección) sale gratis. Un `ctplot` standalone sobre la
  misma biblioteca queda **[fase futura]**.
- **Cairo opcional** (`COMTRADER_HAS_PLOT`): el analizador (info/soe/export) compila headless sin Cairo.
- **Dos niveles de spec**:
  - **Auto-layout**: `comtrader plot relayA:VAY,VBY,VCY relayA:IAW,IBW,ICW --digital relayA:TRIP`.
  - **Manual**: `plot --spec FILE.json`, posicionamiento en puntos, header con tablas,
    decoraciones. Hereda `comtrader-plot-spec-v1` de la 0.1, con señales por `record:channel`.
- **Eje x en tiempo de proyecto**: aplica el `offset` de alineación; superponer registros de
  distinta tasa es automático.
- **Marcas verticales** (spec, de la figura): `"xmarks": [{"at": x, "label": "BUS3"}]` traza una línea fina en
  todos los ejes en x (unidades del eje x mostrado) y su rótulo girado sobre el primer eje, en una banda reservada.
- **Marcas del eje y** (spec, por eje): `"scale"` multiplica lo mostrado (V → pu) y las marcas se
  eligen redondas en esa unidad; `"ystep"` fija su separación en la misma unidad (0,5 pu).
- **Marcas de la secuencia de eventos** (spec, por señal digital): `"mark": true` marca todos
  sus cambios en la ventana; `"first"` solo el primero; `"rise"`/`"fall"` solo esos flancos. Cada
  marca va a la banda sobre las barras (`TRIP↑:0.2`, ms desde el trigger) y traza una línea
  punteada por todos los ejes, cortada donde cruzaría el texto de la banda.
- **Plano R–X** (`"x": {"column": "Zab_R"}` con `Zab_X`): con `--window` el eje x por columna
  toma solo las filas de ese intervalo de tiempo (la trayectoria de una impedancia durante la
  falla). Un valor muy fuera de `ylim` se recorta antes de llegar a Cairo.
- **Ganancia por señal** (spec, por señal): `"gain": 2000` multiplica esa señal sola, antes de la
  escala del eje: refiere el secundario de un CT o de un CCVT a su primario, sobre la misma traza.
- **Eje x por columna** (spec `"x": {"column": "hz", "label": "f/Hz"}`): cada traza toma sus
  abscisas de esa columna de su propio registro — tablas que escribe un solver (un barrido en
  frecuencia de `ctp scan -o`, las corridas de un `study.store`). `"marker": "dot"` da la nube.
- **Distribución** (`"x": {"cdf": true}`): los valores de cada columna ordenados en x y en y la
  fracción de filas con un valor menor o igual (cuántas corridas alcanzan un pico).
- **Salida**: PDF/PNG/SVG (Cairo).
- **`view --watch`**: ventana **read-only** que observa `.comtrader/` y re-renderiza al cambiar
  el estado. El sistema de archivos es el bus de IPC entre agente (muta) y viewer (reacciona);
  no rompe el modelo stateless.

---

## 15. Reportes

Un reporte es **composición de página** de tres ingredientes ya en disco: plots (store), tablas
de medidas/hallazgos (`findings.jsonl` + herramientas §9) y metadata (`meta.json`). Reusa el
motor Cairo (`Figure`/`Text`/`Ticks`/tablas) y generaliza el `plot-spec` a multi-página + un
bloque nuevo de tabla de hallazgos.

**Caminos:**
- **A — Reporte Cairo (PDF canónico).** `comtrader report --spec report.json -o report.pdf`.
  Autocontenido, **sin dependencias externas**, determinista. El bloque de tabla puede tirar de
  findings por referencia (`kind`/`subject`).
- **B — Markdown (narrativo/editable).** `comtrader report --md -o report.md` ensambla
  `findings.jsonl` + figuras (PNG/SVG del store); pandoc/weasyprint → PDF si se quiere.
- **C — Auto.** `comtrader report --auto -o report.pdf`: header + analógicas seleccionadas
  agrupadas + tira digital + tabla de stats/fasores + SOE. Una orden, default sensato.

**Plantillas y batch:** una plantilla es un report-spec **parametrizado por registro**, en
`templates/` (versionado). Dos estrategias de binding:
- **Placeholder `$rec`** (primera capa): `$rec.VAY`. Cubre "mismo modelo de relé, muchos
  eventos" con casi cero maquinaria.
- **Roles canónicos** (`V.A`, `I.A`…): para cross-vendor; cada registro declara `roles` en su
  `meta.json` (auto-detectado de `ph`+unidades, override con `comtrader map`).

```
comtrader report --template templates/fault.json --records relayA,relayB -o reports/   # PDFs separados
comtrader report --template templates/fault.json --records '*' --merge -o book.pdf      # un PDF multi-página
comtrader report --template templates/fault.json folder/*.cfg --merge -o book.pdf        # stateless, por glob
```

- **Las tablas de medidas se recalculan por registro** → la plantilla es una hoja de análisis
  uniforme (gráficos + números comparables entre eventos).
- `report` es **read-only** (no entra en `history`); la plantilla es artefacto de autoría
  versionado. Determinista: misma plantilla + mismos registros → mismos PDFs.

---

## 16. Generación de COMTRADE (writer)

- Toma señales del store (físicas) y emite `.cfg` + `.dat` (+ `.hdr`/`.inf` si aplica), usando
  el bloque `comtrade` de passthrough del `meta.json`.
- **Default propuesto: revisión 2013 + `.dat` float32** → round-trip sin pérdida. Para
  herramientas antiguas: `--rev 1999 --dat int16` (cuantiza eligiendo `a,b` por canal desde el
  rango/`abs_max`).
- **Nombres de un store en COMTRADE:** el canal conserva su nombre del store, así que
  se llama igual en el store, en el COMTRADE y en Comtrader (`V:M.a` → `r.V:M.a`). Los campos
  propios de COMTRADE llevan lo demás: `ch_id` = el nombre (`V:M.a`), `ph` = la fase (`A`),
  `ccbm` = la barra o el elemento (`M`), `uu` = la unidad (`V`), y `station_name` = el caso.
- **Frecuencia:** la del registro (`line_frequency`), o `--freq 50|60`; nunca un valor por
  defecto (el `.cfg` la declara y todo lector la toma como la fundamental). Un store la
  lleva cuando el caso arranca en régimen permanente; si arranca de cero, se pasa `--freq`.
- El lector acepta los cuatro tipos de `.dat` (ASCII, BINARY, BINARY32, FLOAT32) con fin de
  línea CR LF o LF: todo lo que el writer emite se relee igual.
- Combinar señales de distinta tasa en un COMTRADE requiere grilla común (`resample`); derivadas
  intra-registro (misma tasa) no.
- **[abierto]** ¿Con qué herramientas deben ser compatibles los COMTRADE generados? Define el
  default de `--rev`/`--dat`.

---

- **Mismos bytes en todo sistema.** El `.cfg` y el `.dat` ASCII terminan cada línea en CR LF
  (C37.111), escritos en modo binario: Linux y Windows dan el mismo archivo. Un PDF de `plot`
  lleva su fecha de creación; con `SOURCE_DATE_EPOCH` (convención de builds reproducibles)
  la fecha queda fija y la misma figura da el mismo archivo (los `run.sh` de los ejemplos la fijan).

## 17. Concurrencia

- Escritura **atómica** de `session.json` y del store: temporal + `rename`.
- **Lock** de escritura (`.comtrader/lock`, estilo `index.lock`) para mutadores; las consultas
  no necesitan lock. Permite sub-agentes en paralelo sin pisarse.

---

## 18. Migración desde 0.1

**Se reutiliza (núcleo intacto):**
- `Comtrade` (parser cfg/dat), `Signal*`, `SignalFile`, `cfg_analog`/`cfg_digital`, `Limits`.
- Capa Cairo: `Figure`, `Axe*`, `Signal{Analog,Digital}`, `LineSpec`, `Color`, `Ticks`,
  `X/YTicks`, `Text`, `Position`.
- `app/Json.hpp`, formato `.pkg` (manifest + columnas) y `comtrader-plot-spec-v1`.

**Se elimina:**
- `app/AgentApp.{cpp,hpp}` (REPL JSON-lines) y `app/ShellApp.{cpp,hpp}` (REPL humano).
  Reemplazados por subcomandos stateless con `--json`.

**Se transforma:**
- `app/Session`: deja de ser long-lived. Gana `load()` (de `session.json`) y `save()` (atómico).
  Cada comando: cargar index → operar → persistir → salir.
- `main.cpp`: pierde `agent`/`shell`; gana los verbos nuevos y el descubrimiento de `.comtrader/`.
- Se introduce la abstracción `Reader`/`Writer` sobre el store canónico
  (`ComtradeReader`/`ComtradeWriter`/`CsvWriter`/`MatWriter` primero), el módulo de plot/report
  desacoplado, y las herramientas de medición (§9).

---

## 19. Decisiones abiertas y fases futuras

- **[abierto]** Default de revisión/formato del COMTRADE writer (§16).
- **[abierto]** Alcance de eventos SOE: solo digitales vs. umbrales analógicos / anotaciones (§7).
- **[hecho 2026-07-11]** `Pl4Reader` (ATP/EMTP), analógicas: `io/Pl4Reader.{hpp,cpp}` lee
  el binario PISA y el dialecto ASCII `10f10.` y los mapea al modelo meta canónico;
  `open FILE.pl4` registra el record (single-file, sin siblings), `select` materializa vía
  `store::materializePl4`, `samples` exporta CSV directo del reader. Nombres store-safe
  (sin `:`, que rompe el addressing REC.CH): `V_<bus>`, `I_/V_/E_<from>_<to>`, `_GND`
  (blank/TERRA/índice 1), `M_<name>`, duplicados `_2`. El ASCII no registra V-vs-I en
  pares → se nombran `I_*` (caso común). Verificado 0.0 exacto contra los readers de
  referencia de CTP (`pl4bin.py`/`pl4ascii.py`) sobre los goldens. Pendiente: mapeo de
  switches a digitales; dialecto ASCII "wide" (pl4.h de Renzo); multirate no aplica.
  Primer consumidor: `CTP make validate-report` (ATP vs CTP superpuestos por canal).
- **[fase futura]** `resample` para aritmética inter-registro de distinta tasa.
- **[fase futura]** `ctplot` standalone sobre la biblioteca de plot.
- **[fase futura]** Armónicos/THD y características de zona como medidas built-in (§9 Tier 3).
- **[fase futura]** `Pl4Writer`, otros formatos de export.
