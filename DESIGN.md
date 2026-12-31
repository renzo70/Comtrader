# Comtrader — Diseño

Rediseño de Comtrader con filosofía **Linux/UNIX tipo git**: sin modo interactivo
(shell/REPL), estado de proyecto persistido en disco, comandos one-shot que componen
con el resto del sistema y están pensados para que un agente los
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
LECTORES                        STORE CANÓNICO                       ESCRITORES
ComtradeReader     ─┐      signals/<rec>/<CH>.f32|.f64 (físico)   ┌─ ComtradeWriter
Pl4Reader          ─┤      signals/<rec>/digital.json            ├─ CsvWriter
CevReader          ─┼──▶   signals/<rec>/meta.json                ├─ MatWriter
CsvReader          ─┤      + session.json (selección/alineación)  └─ Pl4Writer [fase futura]
MatReader          ─┤
PscadReader        ─┤
PowerFactoryReader ─┘
                                       │
                                       ▼
                         Plot / Report (draw/) ─ consumidores del store
```

- **Dos bibliotecas** (2026-12-21), ninguna dibuja ni tiene línea de comandos ni proyecto:
  - `libcomtrade`: COMTRADE solo (`core/`, `io/ComtradeReader`, `io/ComtradeWriter`,
    `io/ComtradeStream`). Leer y escribir C37.111 1991/1999/2013, un registro completo o muestra
    a muestra. Es lo que enlaza un fabricante que genera COMTRADE en su equipo, sin nada más de
    Comtrader.
  - `libcomtrader`: sobre la anterior, el store, los otros formatos que se leen en él (`.pl4`,
    `.cev`, PSCAD, PowerFactory, CSV, `.mat`; Dewetron más adelante), las mediciones y el análisis de fallas
    (`lib/Record`, `store/`, `measure/`). `Record::open` abre todos ellos: quien solo quiere
    las formas de onda (para reproducirlas con un DAC, por ejemplo) no pasa por la línea de
    comandos ni por un proyecto.
  - El programa (`app/`, `draw/`, `view/`, la página) va sobre las dos.
  - `cmake --install build --component library` instala las dos con sus encabezados
    (`include/comtrader/`) y lo que lee `find_package(Comtrader)`: `Comtrader::comtrade` y
    `Comtrader::comtrader`. `install.sh` no las instala. `tests/library_package.sh` las instala
    y compila otro proyecto sobre ellas (`tests/recorder/`).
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
  (`segments:[{start_sample,rate,samples}]`, COMTRADE `nrates>1`) · `explicit` (`file:"time.f64"`).
- **Varias bases de tiempo** (`clocks`, 2026-12-30, §21): un registro cuyas señales están a
  pasos distintos sobre el mismo tiempo (una corrida de CTP que resuelve partes del circuito
  a pasos distintos) lleva `clocks` en vez de `time`, cada señal dice su `clock`, y `version`
  es 2. Un lector rechaza una versión que no conoce.
- **Un registro por frecuencia de muestreo** (2026-12-19): `open` de un COMTRADE con `nrates>1`
  hace un registro uniforme de cada tramo: el primero con el alias, los otros `ALIAS~2`,
  `ALIAS~3`... Cada uno es un `.cfg`/`.dat` de una sola frecuencia en su directorio
  (`rate.cfg`, `rate.dat`): las muestras del `.dat` copiadas tal cual, nada interpolado; el
  `.cfg` igual salvo la frecuencia y la hora de la primera muestra, que es la del tramo (su
  estampa en el `.dat`; sin estampas, un periodo del tramo anterior después de su última
  muestra). `source.rate` dice `{part, of, cfg, dat}`. `align --by abs-time` los pone en su
  lugar. `multirate` queda solo para leer el `.cfg` entero (`info FILE.cfg`).
- **Sin frecuencia de muestreo** (`nrates 0`, 2026-12-20): los tiempos son las estampas. `open`
  lee las estampas y hace un registro uniforme de cada tramo de paso constante (en general uno),
  a la frecuencia que muestran: un número entero de Hz cuando las estampas, redondeadas a su
  unidad, no lo distinguen de él (4800 Hz con estampas de 208 y 209 µs). Un salto de paso mayor
  que dos unidades de la estampa y que el 5 % abre otro tramo; estampas que no avanzan son un
  error. Leído entero, su `time.type` es `stamps`.
- **Códigos de tiempo de 2013** (2026-12-20): `time_code,local_code` y `tmq_code,leapsec` se leen
  a `timestamps` tal cual, y `time_code` además a `utc_offset` (segundos; `-5h30` → −19800; `x`
  no da ninguno). `align --by abs-time` compara los relojes en UTC si todos los registros dicen su
  `utc_offset`; si unos sí y otros no, los toma como leen y lo avisa. `export` de 2013 escribe los
  códigos del registro; sin ellos, `0`. Las horas se comparan sin zona horaria ni horario de
  verano, al nanosegundo (`core/CivilTime.hpp`): `abs-time`, `trigger`, `--clock` y el desfase del
  disparo.
- **Lo que la norma deja vacío o viejo** (2026-12-21): el lector exige solo los campos críticos
  (en un canal analógico `An`, `a`, `b`; en uno de estado `Dn`; los conteos, las frecuencias y el
  tipo del `.dat`). Un campo no crítico vacío toma su valor por defecto (`skew` 0, razón 1:1, P/S
  desconocido, frecuencia de la red desconocida). Una línea de canal con los campos de 1991 se lee
  como de 1991 aunque el archivo diga 1999 o 2013; una primera línea sin año es de 1991. La
  estampa y el número de muestra binarios son enteros sin signo. Lo que se sale de la norma y se
  lee igual -- `TT` distinto de `A + D`, una revisión desconocida, un `.dat` más corto que lo que
  cuenta el `.cfg` (se leen las muestras que hay) -- queda en `source.warnings` y `open` lo avisa.
- **Archivos opcionales y calidad del tiempo** (2026-12-21): el `.hdr` (texto libre) y el `.inf`
  junto al `.cfg` quedan en `source.hdr` y `source.inf`; `info` muestra el texto del `.hdr`, la
  ruta del `.inf`, los avisos, y en 2013 `time_code`, `local_code`, la calidad del reloj
  (`tmq_code`, el código de IEEE C37.118: 0 sincronizado, 1..B error menor que 1 ns..10 s, F
  falla) y el segundo intercalar. **[por verificar con la norma]** la tabla de `tmq_code`, y qué
  escribir en `time_code` y `tmq_code` cuando no se saben: hoy `0`, que `info` lee como
  sincronizado.
- **Datos faltantes** (2026-12-19; 1999 corregido el 2026-12-29): lo que C37.111 marca como
  faltante -- `99999` en ASCII de 1991 y de 1999 (1999, 6.3: el máximo válido es 99998), un campo
  vacío en ASCII (cualquier revisión; **[por verificar con la norma 2013]** que 2013 lo use),
  `0x8000` en BINARY, `0x80000000` en BINARY32 -- se guarda como NaN en el store. `select` avisa cuántos hay por canal y `meta.analog[ch].missing`
  los cuenta; las estadísticas no los cuentan. El gráfico deja un hueco y una medición cuya
  ventana toca uno da NaN. Un estado digital no tiene faltante: un campo vacío repite el último.
  Con frecuencia de muestreo la estampa no se lee (2013 la deja vacía); sin ella, una estampa
  vacía es un error. Un valor ASCII con decimales se lee entero, no truncado.
- **Lo demás de 1999 al leer** (2026-12-29, revisado con IEC 60255-24:2001): un campo del `.cfg`
  puede empezar con un espacio (5.3): nombre, fase, `ccbm` y unidad se leen sin los espacios de
  los extremos (`" kV"` es `kV`, y su prefijo cuenta). Un `.dat` dividido en `.D00`, `.D01`...
  (6.2) se lee unido: las partes se copian juntas a la carpeta temporal del sistema (la del
  registro no se escribe) y `open` lo avisa. Sin `.dat` ni partes, `open` avisa y el registro
  no tiene muestras. Un `0x1A` termina el `.dat` ASCII (6.3), aunque el archivo venga corto.
- **`source.checksum`** detecta "el `.dat` cambió bajo tus pies".
- **Nombres de una corrida de CTP** (2026-12-15): el canal se llama como la expresión que lo
  registra en el lenguaje del caso -- `Foz500.a.v` (la tensión de un nudo), `BFoz.a.i` (la
  corriente de un elemento), `L1.vb` (la tensión entre sus bornes), `T23.i[1]` (un conductor de
  un elemento multiconductor), `G.id` (una magnitud de una máquina), `ctl.id` (un canal del
  control, con su nombre); el digital de un interruptor es `K.a.closed`. Lo que el canal es no
  se adivina del nombre: va como dato -- `unit` (`V`, `A`), `kind` (`node_voltage`,
  `branch_voltage`, `branch_current`, `tacs`, `models`, `machine`), `stats` (`abs_max`, `rms`,
  `max`, `min`, `mean`) y `pl4` (sus dos nombres en un `.pl4` de ATP: el nudo y `""`, o los dos
  nudos de la rama): así `compare` empareja una corrida con el `.pl4` de ATP del mismo caso
  (`BAR_BA.v` ~ `V_BAR_BA`, `W1.i` ~ `I_B_DL`), con la regla del lector de `.pl4`.
- **`groups`** (aditivo, 2026-11-30; lo escribe CTP): los canales como unidades del
  circuito -- una barra (sus conductores), un elemento repetido por fase (un interruptor
  trifásico), los conductores de un elemento multiconductor. Llave = el nombre del grupo en
  el lenguaje (el objeto y la magnitud); miembros por nombre:
  ```json
  "groups": {
    "Foz500.v": { "of": "bus", "set": "ac3",
                  "channels": { "a": "Foz500.a.v", "b": "Foz500.b.v", "c": "Foz500.c.v" } },
    "BFoz.i":   { "of": "element", "set": "ac3",
                  "channels": { "a": "BFoz.a.i", "b": "BFoz.b.i", "c": "BFoz.c.i" } },
    "T23.i":    { "of": "conductors", "set": "",
                  "channels": { "0": "T23.i[0]", "1": "T23.i[1]" } }
  }
  ```
  **Un grupo vale por sus miembros** donde se da una lista de canales: `select -a P.v`,
  `stats r.L1.i`, `analyze --v P.v --i L1.i`, una señal `{"ref": "r.P.v"}` de una figura (un
  trazo por fase, rotulado A, B, C y con su color) y el layout del visor. `analyze` y `look`
  toman las fases de un conjunto `ac3` de su grupo, no del nombre.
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
canal que cambia (primer cambio y su sentido, cuántos, estado final), en orden del primer cambio.
El texto da cada instante dos veces: en segundos del proyecto (`t/s`, lo que toman `--at` y
`--window`) y en ms desde el disparo del primer registro (`ms→trig`, como `table` y las figuras),
con los decimales que separan una muestra de la siguiente (2026-12-21).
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
comtrader check ARCHIVO.cfg|.cff...               # el archivo contra su revisión de C37.111 (sin proyecto)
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
comtrader analyze [REC ... | FILE ...] [--v VA,VB,VC] [--i IA,IB,IC] [--trip NAME] [--k0 M,D | --z1 M,D --z0 M,D] [--save] [--web]
```

### Salidas

```
comtrader samples [--ch ...] [--window a,b] [-o FILE.csv]
comtrader export --csv DIR | --mat FILE | --comtrade PREFIX [--rev 2013|1999|1991] [--dat float32|int16|ascii]
comtrader export --pkg DIR
comtrader note "texto" [--refs f2,f3]            # conclusión libre → findings.jsonl
comtrader plot REC.A,B REC.C ... [--digital REC.D] [-o FILE.pdf|png|svg]   # auto-layout
comtrader plot --spec FILE.json                   # layout manual preciso
comtrader report ...                              # ver §15
comtrader view [REC ... | FILE ... | --live NAME] [--spec FIG.json] [--port N] [--no-browser]   # el visor (§14.1; en vivo §14.3)
```

### Referencias a canales: `REC.CH`

Un canal se nombra **registro punto canal**, `r.VA`, como las rutas objeto.miembro: el
registro es el objeto y el canal su miembro. Un canal suelto (`VA`) es del
registro activo; en una lista `r.VA,VB,VC` los sueltos heredan el último registro nombrado.
El nombre del canal puede llevar puntos y dos puntos (`B1.a.v`), así
que lo que va antes del primer separador es un registro solo si existe uno con ese nombre
(`i3.B1.a.v`). Por eso un alias de registro no lleva `.`, `:` ni `,`: `open --as` los
rechaza y el alias por defecto (el nombre del archivo) los cambia por `_`. La forma antigua
`r:VA` se sigue leyendo (specs de figuras, sesiones y `history` existentes); lo que Comtrader
escribe usa `r.VA`.

**Suma de canales** (2026-12-15): `r.IAW+IAX` es la suma, muestra a muestra, de dos canales del
registro: la corriente de línea de una bahía de interruptor y medio, cuyos dos TC entran por
separado (`--i r.IAW+IAX,IBW+IBX,ICW+ICX`); también la residual de un juego (`r.IA+IB+IC`). Vale
donde se lea un canal (`stats`, `phasor`, `sequence`, `power`, `impedance`, `locate`, `analyze`,
`plot`, `table`, y `Record::column` en la biblioteca): la hace `store::readColumn`. Un nombre que ya
es un canal es ese canal aunque lleve `+`. El registro se nombra una vez (o igual en cada término);
términos de registros distintos se rechazan. Los términos van en una misma base de tiempo y unidad
(`A` con `kV` no suma) y, si los valores son secundarios, con la misma relación. La relación de la
suma (para `--secondary`) es la de su primer término. Solo `+`: `-` es parte de muchos nombres.
`analyze` no suma por su cuenta: dos juegos de corrientes pueden ser los dos interruptores de una
bahía o los dos circuitos de una línea doble, y los nombres no lo dicen.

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
  (ventana de ciclos enteros de la fundamental). La frecuencia es `--freq`, la que el registro
  declara (`line_frequency`) o, sin ninguna de las dos, la que se mide (abajo).
- **Un ciclo que no es un número entero de muestras** (2026-12-21): 960 Hz en un sistema de 50 Hz da
  19,2 muestras por ciclo, y la DFT de 19 se equivocaba en 0,75 % y 4° (1234,5 Hz: 1,1 % y 11°). El
  fasor de un tramo es la senoide a f0 que mejor lo ajusta (`measure::fitPhasor`, mínimos
  cuadrados): exacto para una senoide, y sobre ciclos enteros es la DFT. Los filtros coseno y
  Fourier de la serie (`impedance`, `locate`) tienen su propia ganancia a f0 cuando el ciclo no es
  entero, y el retardo de cuarto de ciclo no es de 90° si N no es múltiplo de 4 (600 Hz a 60 Hz: 10
  muestras, 3 de retardo, 108°): el fasor se despeja de las dos lecturas con esas ganancias. El
  inicio (`x(n) − x(n − ciclo)`) toma el ciclo entre dos muestras, interpolado.
- `--at t` fuera del registro es un error (antes daba 0 A); un ciclo con muestras faltantes, también.
  `stats` no cuenta las faltantes (`missing`). La frecuencia declarada se comprueba en los canales
  que se miden: si sus ondas muestran con claridad la otra (un .cfg que quedó en 60 Hz en un sistema
  de 50), error que pide `--freq` (antes: ninguna falla, sin decir por qué).
- **La frecuencia es de un lugar, no del registro** (2026-12-19): los dos lados de un enlace de
  continua pueden estar a 50 y a 60 Hz en la misma corrida. Si el registro no la declara, cada comando
  la mide en las señales que usa (`measure::systemFrequency`: un seno ajustado a tres ciclos, desde el
  principio, hasta dos tramos seguidos que coincidan) y dice en cuál: `50 Hz (measured on B2.a.v)`,
  `frequency_measured_on`. Da 50 o 60, o nada: nunca una suposición. Un canal que no la muestra (una
  corriente nula, una continua) toma la de las tensiones del registro si todas coinciden; si no, se
  pide `--freq`. Tensiones de un lado con corrientes del otro se rechazan. `intervals` de un estado
  (0 o 1) no la usa.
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
- `power` — `P/Q/S` por fase y trifásica desde fasores de `--v`/`--i`, en W, var y VA sea cual sea el
  prefijo de las unidades del registro (kV, A; corregido 2026-12-15: multiplicaba kV por A y decía W).
  El texto lleva un prefijo común (`S = 177.9 MVA`); `--json` va sin prefijo y lo dice (`units`).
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
- **Línea doble** (2026-12-15), en `impedance` y en `analyze`: `--parallel CANAL` con `--k0m MAG,DEG`
  (o `--z0m MAG,DEG` junto a `--z1`; k0m = Z0m/(3 Z1)). La secuencia cero del otro circuito de la torre
  se acopla en este, y la caída a lo largo de una fase fallada a tierra es
  m·Z1·(Ifase + k0·IR + k0m·IRp), con IRp la residual de la línea paralela (sus tres fases sumadas),
  medida en el mismo extremo y con el mismo sentido (hacia la línea). `CANAL` es esa residual: un canal
  (`IN2`) o las tres fases (`IA2,IB2,IC2`, que se suman). Solo entra en los lazos ag, bg, cg: los lazos
  entre fases no llevan secuencia cero (`impedance` lo rechaza en ellos, `analyze` lo dice). Sin ella un
  lazo a tierra de línea doble lee la falla más lejos o más cerca según el sentido de la corriente del
  otro circuito (en la prueba, 18 % más lejos con k0 solo; 1 % con k0 y k0m). `locate` no la tiene.
- `impedance --z1 MAG,DEG --z0 MAG,DEG` (2026-12-11): k0 = (Z0 − Z1)/(3 Z1) desde la línea,
  como lo toma `locate` (la razón no cambia entre ohmios primarios y secundarios).
- **Formas en el plano R–X** (spec, por eje, `"shapes"`): `{"line": "MAG,DEG"}` la línea desde el
  origen; `{"on": "MAG,DEG", "m": M}` un punto a m veces ella, con `"m"` un número o
  `{"json": F, "path": P}` (lo que escribió `locate --json`); `"ratios": "CTR,PTR"` pasa los
  ajustes del relé (ohmios secundarios) a primarios. La trayectoria del lazo, la línea y dónde
  pone la falla cada método, sin un número escrito a mano.
- `look [REC ... | FILE ...] [-o FILE.png] [--window a,b] [--digitals key|all|none|N] [--freq f0] [--each]`
  (2026-12-11; rehecho 2026-12-15): el primer vistazo, sin spec, para una persona y para un agente
  que mira la imagen.
  - **Sobre el archivo, sin proyecto:** `look falla.cfg` (también .cff, .pl4, .cev, .inf de PSCAD, la exportación de PowerFactory, .csv, .mat) corre en un proyecto
    propio en un directorio temporal que se borra al terminar (`app/FileMode`); no deja nada salvo las
    páginas. Lo mismo `soe`, `events`, `timing`, `channels` sobre un archivo. Dentro de un proyecto,
    `look REC` como antes, y escribe el spec junto a la página (FILE.json) para empezar una propia.
  - **Analógicas:** un eje por bahía y magnitud (antes de la última palabra: "B VA" → B; ATP
    `V_BUS3A` → BUS3; nombre corto de relé `IAW`, `VBY` → bahía W, Y, etiqueta IA, VB), color por fase,
    el pico en el título. Las continuas (una batería) aparte y al final; un nivel que apenas se mueve
    (un canal sin uso con su offset: 190 A ± 2) no se dibuja, se nombra («no wave»).
  - **RMS de un ciclo** (spec: `"transform": "rms"`, `"freq"` si el registro no la dice) de las
    corrientes y tensiones mayores, bajo las ondas.
  - **Digitales:** por omisión las clave (disparo, contacto del interruptor, arranque: `TRIP`, `52…`,
    `BRK`, `PICKUP`, `START`), hasta 8; si el registro no nombra ninguna, las primeras en cambiar. El
    resto, con `soe REC --summary`, que la página nombra. `--digitals all|none|N`.
  - **El tiempo es el del proyecto, en segundos**, el mismo de `soe`, `--at` y `--window`; marcas del
    inicio de la falla y del trigger.
  - **Inicio de la falla:** el más temprano de los inicios de cada corriente (`measure::onset`, el de
    `align --by onset`) que el cambio confirma: dentro de un ciclo, x(n) − x(n − ciclo) llega a un quinto
    de su máximo en el registro (descarta una deriva o un pico aislado). Sin corrientes, las tensiones.
    Sin una sola frecuencia (dos sistemas, o ninguna clara): ni inicio, ni RMS, ni segunda página, y lo
    dice (`--freq`).
  - **Segunda página, la falla:** de 3 ciclos antes del inicio a 10 después (FILE.fault.png), dentro
    del registro. No con `--window`.
  - **PDF o SVG** con `-o X.pdf|.svg` (vectorial, para acercarse en un visor): X.pdf y X.fault.pdf.
    Un solo PDF de dos páginas queda para cuando `plot` haga varias páginas, que `report` necesita.
  - **Varios registros:** una página, cada canal sobre sus homónimos de los otros registros (rayado,
    punteado), en el tiempo del proyecto; si no están alineados, el título lo dice. `--each`: una página
    por registro.
  - **`--json`:** las páginas escritas y, por registro, inicio, trigger, pico de cada analógica (o su
    nivel), primer cambio de cada digital que cambia y cuáles se dibujaron.
- `analyze [REC ... | FILE ...] [--v VA,VB,VC] [--i IA,IB,IC] [--trip NAME] [--k0 MAG,DEG | --z1 MAG,DEG
  --z0 MAG,DEG] [--secondary] [--window a,b] [--freq f0] [--save]` (2026-12-15): la falla leída del
  registro, sin spec; encadena lo que ya había. El cálculo está en la biblioteca
  (`measure/Fault.hpp`, `measure::analyzeFault`: tres tensiones y tres corrientes en una base de
  tiempo, cualquiera de los dos juegos puede faltar); el comando pone los canales, los digitales y
  la salida. Sobre el archivo o en un proyecto, como `look`; varios registros, uno tras otro.
  - **Canales:** el juego trifásico de cada magnitud se halla por los nombres (la bahía de `look`; la
    fase por A B C, 1 2 3 o R S T al final; `VAB` no es una fase), sin los planos ni los continuos.
    Corrientes: el juego de mayor pico; tensiones: las de la misma bahía que las corrientes si los
    nombres lo dicen (el nudo `BUS1` y la rama `BUS1-L1F1`), si no el de mayor pico. Los demás juegos
    se nombran (`others`, `channels.other`); `--v`, `--i` eligen, y aceptan sumas (`--i
    IAW+IAX,IBW+IBX,ICW+ICX`: interruptor y medio).
  - **Offset:** la media del ciclo entero anterior a la falla, que una magnitud alterna no tiene, se
    quita de cada canal antes de medir (un registro real traía 65 A: el polo abierto parecía conducir).
    Se informa si pasa de 0,5 % del pico.
  - **Inicio:** `measure::faultOnset` (el inicio de `look`, ahora en la biblioteca), la fase que lo
    muestra primero; de las corrientes, y de las tensiones si ninguna corriente lo muestra. Si en
    ese "inicio" ninguna corriente sube ni ninguna tensión baja, no lo es: el registro empieza en la
    falla (menos de un ciclo antes) y su primer cambio es el despeje; `found: false`,
    `starts_in_fault`, en vez de una falla inventada en el despeje (era ABG).
  - **Muestras faltantes** (NaN): se rellenan con el ciclo anterior (con el siguiente al comienzo)
    antes de medir; una sola echaba a perder todos los fasores y RMS de su ciclo. `filled`: las más
    de un canal. **Juegos:** un canal plano (una fase sin carga, en una falla de otra) entra en su
    juego si otro canal del juego cambia; antes el juego se perdía y la falla quedaba sin corrientes.
    `measure::onset` acepta además un pre-falla de 1,25 ciclos (una simulación que arranca poco antes
    de la falla) cuando la señal no está en cero al empezar.
  - **Tipo:** por las componentes de secuencia de la fase a, como la selección de fase de un relé:
    x2 y x0 en la falla, Δx1 el cambio de la positiva. Sin x2 ni x0: trifásica. Hay tierra si hay x0
    junto a x2, en las corrientes o en las tensiones (un extremo sin fuente a tierra no aporta I0 y
    sus tensiones muestran V0). Con tierra, x0 contra x2 dice qué fase queda aparte (0°, 120°, 240°:
    no depende de la carga) y x2 contra Δx1, a media vuelta entre los dos casos, si esa es la fallada
    (AG) o lo son las otras dos (BCG). Sin tierra, x2/Δx1 más cerca de 60°, 180° o 300°: a-b, b-c,
    c-a. **Evolución:** después del ciclo medido, cada cuarto de ciclo hasta que termina la primera
    corriente; si el tipo gana fases y se mantiene medio ciclo, `fault.evolves` (tipo y ciclo).
    El ángulo de x2/Δx1 se toma de corrientes y tensiones juntas: una carga que responde a la
    falla (motores) gira el de las corrientes decenas de grados (24° en vez de 60° en los dos
    registros a-b del ejemplo 2) y deja el de las tensiones (61°). Si las fases giran a-c-b, lo ve
    (la secuencia mayor antes de la falla) y lo dice.
  - **Despeje:** el cero de corriente del último polo fallado (`measure::flows`, los tramos de
    `intervals`, ahora en la biblioteca); un polo está abierto si después no queda corriente frente a
    la de antes. Si la corriente sigue (la falla se despejó en otro lado y vuelve la carga): donde el
    RMS cae a otro nivel (`"by": "level"`). Sin corrientes no se dice. Si los polos vuelven a
    conducir: `back` de cada polo y `dead_time_ms` (el texto pregunta "a reclose?").
  - **Fasores:** RMS de un ciclo, en tres instantes: antes (el ciclo que termina un cuarto de ciclo
    antes del inicio), en la falla (el último ciclo entero, hasta el tercero, en que la falla sigue
    completa y antes de que abra el primer polo; `partial` si la falla dura menos de un ciclo, y
    entonces el lazo dice que no es su impedancia) y
    después (el segundo ciclo tras el despeje). Fases y secuencias 1, 2, 0; ángulos desde V1 del
    mismo ciclo. En la falla, el promedio de ese ciclo y los que terminan un cuarto, medio y tres
    cuartos de ciclo antes (`averaged`, si caben en la falla): la continua que decae hace girar el
    fasor de un ciclo alrededor de su valor (3 a 4 % de error a tres ciclos con τ = 30 ms) y el
    promedio la cancela (0,6 %); los armónicos siguen fuera, como en cada ciclo. El lazo a-b del
    ejemplo 2, que se mueve, pasó de 5,915 Ω (un punto) a 6,411 (su media en ese tramo).
  - **Máximas:** pico (con su instante) y mayor RMS de un ciclo de cada corriente y de la residual,
    dentro de la falla; menor RMS de cada tensión y su fracción de la de antes.
  - **Lazo:** V/I del lazo de la falla (ag, bc, …; V1/I1 en la trifásica) en el instante de la falla, en
    ohmios primarios (o `--secondary`, con las relaciones del registro); un lazo a tierra lleva k0
    con `--k0` o `--z1`, `--z0` de la línea, y si no se dan lo dice. `--json`: además el camino del
    lazo en el plano R–X, cada cuarto de ciclo (`loop.path`: t, R, X). La figura la hace `impedance`
    con `plot`. No localiza: eso es `locate`. Un lazo en el tercer cuadrante lo dice (`backwards`):
    una falla detrás del relé, o las corrientes con la otra polaridad.
  - **Línea doble:** `--parallel` y `--k0m` (arriba). En la tabla de fasores, la residual de la
    paralela en los tres instantes; en el lazo, k0m y con qué canal.
  - **Otros juegos de corrientes** (`also in`, `also`): cada otro juego trifásico del registro se
    analiza igual (con las mismas tensiones) y, si muestra la misma falla (inicio de corrientes a menos
    de un ciclo, RMS de al menos un décimo del analizado), se dice qué ve: tipo, RMS, y si sus
    corrientes se interrumpen ahí (cero), caen a otro nivel o siguen. Es el otro circuito de una línea
    doble, o los otros extremos en una simulación. **Aviso** (`note`, `notes`): si las corrientes
    analizadas no se interrumpen aquí y las de otro juego sí, la falla puede estar en ese circuito, y
    da el comando para analizarlo (el mayor pico puede caer en el circuito sano con una falla cerca
    de la barra remota). No reconoce una falla entre los dos circuitos.
  - **Disparo:** el primer digital con nombre de disparo que sube alrededor de la falla (`TRIP`; si
    no, uno que lo contenga; si no, `3PT`, `TPA`, `TRP…`), o `--trip NAME`: tiempo desde el inicio y
    hasta el despeje. Los digitales clave de `look` que cambian en la falla, agrupados por instante.
  - **`--json`:** `records.REC` con `found`, `channels`, `rotation`, `fault`, `onset`, `clearing`,
    `trip`, `digitals`, `offset`, `phasors.before|during|after`, `largest`, `lowest`, `loop`, `also`,
    `notes`. Sin
    falla: `found: false` y `reason`, salida 0 (no es un error del comando). `--save`: un finding
    `measurement` con lo esencial.
  - **Pruebas:** `tests/fault_analysis.cpp` (fallas hechas desde sus componentes de secuencia: los
    diez tipos, a-c-b, carga que responde, extremo sin I0, extremo con solo I0, despeje en otro lado,
    fallas cortas, offsets, solo tensiones) y `tests/analyze_file.sh` (los registros de los ejemplos).
    Revisión del 2026-12-21, con registros hechos por un agente desde una línea radial resuelta por
    componentes simétricas (fuera del repositorio): los diez tipos, falla cerca y lejos, con 20 y
    200 Ω, sin carga y con carga pesada, a 600, 960, 1000, 1200, 1234,5, 2000, 4000, 4800 y
    10000 Hz, a 50 y 60 Hz, fuera de la nominal (49 y 51 Hz), con ruido, armónicos, saturación
    recortada, polaridad invertida, falla al principio y al final del registro, sin despeje, de
    medio ciclo, evolutiva, con recierre y con huecos. Tipo, inicio y despeje correctos en todos;
    el lazo dentro de 1 % (lo era de 4 %); `locate` por Takagi dentro de 0,7 %, por reactancia
    exacto sin resistencia de falla (con 20 Ω y carga, −2,7 a −4,4 %: lo propio del método).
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
- `open` de un CSV, de un `.mat`, de una corrida de PSCAD y de la exportación de PowerFactory
  (2026-12-21): como el `.CEV`, se leen una vez a un store (`io/Import`: columnas `.f32`,
  digital.json, meta.json; `source.format` = `"csv"`, `"matlab"`, `"pscad"` o `"powerfactory"`).
  - **CSV** (`io/CsvReader`, `.csv`, `.tsv`): el separador (coma, punto y coma, tabulador,
    espacios) y la coma decimal salen de las últimas líneas: la combinación que deja más
    filas de números y, a igualdad, más columnas. Las líneas de texto sobre la tabla se
    saltan; los nombres son la fila sobre los números, con la unidad entre paréntesis o
    corchetes, o una fila de unidades debajo (solo si todas son unidades conocidas). Sin
    nombres: CH1, CH2... y la primera columna es el tiempo si lo es. El tiempo: una columna
    llamada t, time..., timestamp (s, ms, us, ns por su unidad o su nombre), o de fechas y
    horas ISO (da la fecha del registro; la hora del día sola cruza la medianoche). Vacío,
    NaN, N/A: muestra sin valor. Texto entre los números: error con línea y columna. UTF-16
    (el "texto Unicode" de una planilla) y BOM se aceptan.
  - **MATLAB** (`io/MatReader`, `.mat`): niveles 4 y 5 (v4, v6, v7; v7 comprime cada variable
    con zlib, que se descomprime con un inflate propio, `io/Inflate`; `draw/Deflate` solo
    comprime). Ambos órdenes de bytes. Vectores numéricos y lógicos, matrices por columnas
    (el lado más largo es el tiempo: NOMBRE_1, NOMBRE_2...), estructuras campo a campo
    (NOMBRE.CAMPO), la "structure with time" de Simulink señal por señal (por su `label` o
    el nombre de su bloque). El tiempo: un vector t, time o tout; si no, un número fs (o dt)
    o `--rate`; si no, una matriz cuya primera columna sea un tiempo ([t ia ib ic]). f0 (fn,
    line_frequency...) da la frecuencia del sistema. Lo que no entra (otro largo, complejos,
    n-D, objetos de MATLAB: timeseries, timetable, Dataset de Simulink) queda en
    `source.skipped` y `open` lo dice. 7.3 es HDF5: se pide guardarlo con `-v7`.
  - **Una sola tasa**: `io::uniformTime` ajusta la recta del tiempo contra el índice; cada paso
    debe ser de una muestra (redondeado: un tiempo impreso con pocos dígitos pasa) y ninguna
    muestra a más de medio paso de la recta. Un hueco, un salto atrás o dos tasas se
    rechazan diciendo en qué muestra. Una tasa a 1e-5 de un entero se toma entera.
  - **Digitales**: una columna o vector de 0 y 1 que tiene los dos (o true/false). Una
    corriente nula siempre queda analógica.
  - **El tiempo del archivo se conserva**: `time.start` es el del archivo (−0,05 s si empieza
    antes del disparo) y las transiciones de digital.json están en ese mismo tiempo, como en
    `plot`, `table` y `analyze`. `export` reconstruía los digitales desde 0: con un start
    distinto de 0 los corría; ahora parte de `time.start`.
  - **Frecuencia**: ninguno de los dos la dice salvo que el archivo la traiga (f0 en un
    `.mat`); los comandos la miden como en un `.pl4`.
  - `info` sobre un `.cev`, `.csv`, `.mat`, una corrida de PSCAD o un `.txt` de PowerFactory pasa por `app/FileMode` (los lee a un store);
    sobre un `.cfg` o `.pl4` sigue leyendo el archivo directo.
  - **PSCAD** (`io/PscadReader`, 2026-12-21): el `.inf` nombra los canales, una línea
    `PGB(n) Output Desc="…" Group="…" Max=… Min=… Units="…"` por canal; los `.out` a su lado
    (`NOMBRE_01.out`, `_02.out`…, en orden numérico) traen cada uno el tiempo y sus columnas, sin
    encabezado (si hay una línea de texto arriba, se salta). El número de canales de todos los
    `.out` debe ser el de las líneas PGB y todos con las mismas muestras. Los números se separan
    por espacios o por el signo del siguiente (Fortran los pega: `2.0E+00-9.6E+01`); `D` como
    exponente se acepta. Nombre: `Desc`; un `Desc` en dos grupos lleva su grupo (`Ia_BRK1`);
    `:` pasa a `_` (separa registro y canal). `Group` queda en `source.groups`. Se abre por el
    `.inf` o por cualquier `.out`; un `.inf` sin líneas PGB (el de un COMTRADE) no es de
    PSCAD. En la página, un `.inf` junto a su `.cfg` es del COMTRADE. Formato tomado de la
    ayuda de PSCAD descrita en fuentes públicas; no se probó con archivos del programa.
  - **PowerFactory** (`io/PowerFactoryReader`, 2026-12-21): la exportación de resultados de una
    simulación (ElmRes por "Export results" o por Python), `.csv` (coma o punto y coma, coma
    decimal) o `.txt` (tabulador). Se reconoce por la cabecera: una fila de objetos
    (`Grid\G1.ElmSym`, o el nombre corto) sobre una fila de variables (`b:tnow in s`,
    `m:u:A in kV`: letra, dos puntos, variable, " in " y la unidad); basta la de variables, en
    la línea 1 o 2, con al menos dos. Se lee con el mismo lector de tablas del CSV
    (`io/CsvTable`, `detail::readCsvTable`). Nombre del canal: OBJETO.variable, el objeto sin
    ruta ni clase (`.ElmXxx`), la variable sin el prefijo `m:` y con `:` → `_` (`G1.speed`,
    `Bus 1.u_A`); sin fila de objetos, la variable sola. La columna 0 es el tiempo (s, ms, us,
    min, h). Un instante escrito dos veces (antes y después de un evento) guarda el segundo
    valor (`source.instants_twice`); un tiempo que retrocede es error.
  - **Paso variable**: una corrida RMS o EMT de paso variable no tiene una tasa. Primero se
    prueba `uniformTime` con tolerancia según la resolución con que se imprimió el tiempo (seis
    decimales: un paso de 10 ms con dos decimales de error no es otra tasa). Si no pasa, se
    pone en una grilla del paso más usado (redondeado a cinco cifras, 1/entero si lo es),
    desde el primer instante, interpolando linealmente entre los puntos de la simulación; un
    digital mantiene su estado. `source.resampled` guarda el paso, las muestras del archivo y
    cuántas no caían en la grilla, y `open` lo dice. Si el paso más usado es menos de la mitad
    de los pasos, o la grilla tendría más de 4 veces las muestras, se rechaza pidiendo exportar
    a paso constante (PowerFactory lo hace al exportar). Decisión: un registro de Comtrader
    tiene una tasa; se interpola en vez de rechazar porque las exportaciones RMS comunes
    corren la grilla tras cada evento (10,000, 10,005, 10,011667, 10,021667…).
  - Formato verificado fuera del repositorio con exportaciones públicas en GitHub
    (hallvar-h/TOPS, georgkordowich/diffpssi: 16 canales a 200 Hz sin interpolar;
    Accacio/scripts_powerfactory: RMS puesto a 100 Hz, 1500 de 2601 muestras fuera de la
    grilla, igual a `numpy.interp` en ~1e-6) y con las páginas de preguntas de DIgSILENT
    sobre exportar y remuestrear resultados.
  - Probado en `tests/formats.cpp` con archivos que escribe la prueba como los escriben sus
    programas (planilla europea, fechas ISO, v4, v5 en los dos órdenes, v7, Simulink, la
    cabecera de un 7.3, un `.mat` cortado en cualquier punto), y fuera del repositorio
    contra archivos de SciPy (`savemat` v4, v5, v7, la estructura de Simulink) y con
    archivos dañados al azar bajo AddressSanitizer.
- `plot`, página de reporte (2026-12-09): `"facts"` = bloque "CLAVE : valor" en columnas bajo
  la cabecera, medido de los registros (fasor de un ciclo, muestra de una serie, primer
  flanco de un binario, en un instante o en el primer flanco de otro binario); `"spans": true`
  en un eje digital escribe a la derecha los intervalos activos de cada fila (":102-220"; los
  ejemplos ya no lo usan: ocupaba el ancho de los gráficos, y `soe` da los instantes);
  `"bands"` con `"label"` nombra el alcance a la derecha del eje, en un margen propio (2026-12-21:
  antes lo daba solo el de `"spans"`); `--record REC` dice de qué
  registro son los canales sin registro, así un spec dibuja cualquier registro.

**Tier 3 — diferido a externo / [fase futura]:** THD/armónicos completos, características
de zona (mho, cuadrilateral) sobre el plano R–X, cálculos específicos de relé.

Ejemplo:
```
$ comtrader stats relayA:IAW --metric abs_max,argmax_t --json
{"ok":true,"relayA:IAW":{"abs_max":2174.76,"unit":"A","argmax_t":0.0123}}
```

### Cuánto creerle a un fasor (2026-12-21)

`measure::sineResidual` ajusta por mínimos cuadrados un nivel, una rampa y la senoide a f0 sobre
el ciclo, y devuelve el RMS de lo que queda dividido por el RMS de la senoide. El nivel y la rampa
no cuentan en contra: un offset y un DC lento los maneja el filtro.

Valores medidos:
- un ciclo limpio deja menos de 1 % (0,1 a 0,3 % en el ejemplo 1; 0,23 % como máximo en las 95
  fallas de `accuracy`);
- 5 % de cada armónico 3, 5 y 7 deja 8,7 %, que es √3 · 5 %;
- un ciclo que contiene el inicio o el despeje deja 20 % o más.

Sobre 10 % (`kNotSine`), `analyze` y `phasor --at` dicen que el fasor es aproximado. En texto es
solo ese aviso, y la salida normal no cambia. En `--json` va `residual_pct` en cada fasor.

En `analyze`:
- en la falla promediada se toma el mayor de los cuatro ciclos;
- no se informa en un canal bajo el 5 % del mayor de su tipo (una corriente después del despeje
  es ruido, no hay senoide contra la cual medir).

Lo que mostró: en el ejemplo 2 (a-b), los ciclos de 0,09 a 0,15 s quedan entre 6 y 38 %, y desde
0,17 s bajan de 2,5 %. `analyze` toma la falla en el ciclo hasta 0,14 s, todavía deformado, y
avisa por ICW (16 %).

Queda abierto elegir para la falla el ciclo más limpio entre los que hay. Cambiaría el lazo del
ejemplo 2.

### Precisión verificada (2026-12-21)

`tests/accuracy.cpp` (ctest `accuracy`) trabaja 95 fallas en una línea radial de 132 kV con
componentes simétricas, así que cada respuesta se conoce exactamente. Las escribe como COMTRADE con
`io::ComtradeStream` y se las pasa al programa (`analyze`, `locate`) como un usuario. Por cada
caso mide el error del tipo, el inicio, el despeje, el lazo (magnitud y ángulo), la corriente y
la tensión en la falla, y la ubicación por reactancia y por Takagi.

Grupos de casos:
- los diez tipos, al 10, 50 y 90 % de la línea;
- sin offset;
- de 1000 a 10 000 Hz, a 50 y 60 Hz;
- ruido de 1 y 5 %;
- armónicos 3, 5 y 7;
- resistencia de falla de 5 y 20 Ω.

Imprime la tabla del README y falla si un caso pasa su límite.

Lo que mostró:
- Sin offset, todo da 0,00 %. El error que queda (hasta 0,6 % en el lazo y la corriente) es el DC
  decreciente que el promedio de cuatro ciclos no cancela del todo.
- El inicio sale hasta 0,74 ms tarde: la corriente de falla parte de la de carga sin escalón.
- Con armónicos, el despeje sale hasta 1,1 muestras antes. Por eso su límite es de dos muestras.
- La reactancia con 20 Ω de falla y carga erra 6 % de la línea: es el error del método. Takagi
  queda en 0,6 %.
- El ruido de la prueba usa `std::normal_distribution`, que da otros números en otra biblioteca
  estándar (macOS). Los límites tienen margen para eso.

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
- `comtrader help --json` lista los comandos y lo que cada uno recibe (descubribilidad para el
  agente). Además de `name`, `summary` y `usage` (el texto para la persona), cada comando trae
  `positionals` y `options`, dato por dato (`app/CommandArgs.cpp`), para que un programa que
  escribe órdenes —la gramática de un agente, el completado de una shell— no nombre una opción
  que no existe y dé a cada una un valor de la forma correcta:
  - `arg` (posicional) o `flag` (opción, con sus `alias`); `value` es el nombre del valor como
    lo escribe el uso; `help`, una línea.
  - `type`: `switch` (sin valor), `word` (una de `words`), `number`, `integer`, `text`, `path`,
    `id`, `record`, `channel`. El propio JSON los define en `types`.
  - `or`: otros tipos que el valor admite; `words` con otro tipo: palabras que también valen
    (`--rate 20000|auto|full`).
  - `list`: varios separados por comas en un argumento; `size`: exactamente tantos
    (`--v VA,VB,VC`, `--z1 MAG,DEG`).
  - `required`; `repeat` (un posicional: varios; una opción: más de una vez).
  - `common`: las opciones de todo comando (`--json`, `--help`).
  Qué opciones van juntas o se excluyen sigue en `usage`; eso lo responde el comando con su
  error. `tests/help_schema.cpp` contrasta el esquema con las líneas de uso y con las opciones
  que lee el código de cada comando: una opción nueva sin declarar, o declarada sin existir,
  hace fallar la prueba.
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

## 12. Interacción con agentes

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
- **Sin bibliotecas** (2026-12-17; antes Cairo + FreeType, opcionales): `Comtrader/draw/` escribe
  PDF, SVG y PNG directamente. Un contexto con la forma de la parte de Cairo que el ploteo usa
  (trazos, rellenos, guiones, uniones, recorte rectangular, save/restore, giro, texto);
  las fuentes TrueType embebidas se leen de sus bytes (`draw::Font`: cmap, hmtx, glyf) y van
  a PDF y SVG como subconjunto (el texto sigue siendo texto, se busca y se copia); el PNG
  sale de un rasterizador con suavizado propio y su deflate. Los tres formatos usan las
  mismas métricas, sin hinting: el PNG ya no difiere del PDF. Compila también en el motor
  WebAssembly: la página puede dar la figura de `plot --spec`, la misma byte a byte.
- **Dos niveles de spec**:
  - **Auto-layout**: `comtrader plot relayA:VAY,VBY,VCY relayA:IAW,IBW,ICW --digital relayA:TRIP`.
  - **Manual**: `plot --spec FILE.json`, posicionamiento en puntos, header con tablas,
    decoraciones. Hereda `comtrader-plot-spec-v1` de la 0.1, con señales por `record:channel`.
- **Eje x en tiempo de proyecto**: aplica el `offset` de alineación; superponer registros de
  distinta tasa es automático.
- **Marcas verticales** (spec, de la figura): `"xmarks": [{"at": x, "label": "BUS3"}]` traza una línea fina en
  todos los ejes en x (unidades del eje x mostrado) y su rótulo girado sobre el primer eje, en una banda reservada.
- **Lugar de la leyenda** (spec, de la figura o de cada eje, 2026-12-29): `"legend_at"`:
  `"top"` (por omisión, una línea arriba a la derecha dentro del recuadro), `"right"` (una
  columna al costado del recuadro, en un margen propio, como la lleva el visor) o `"none"` (sin
  leyenda). La de un eje gana a la de la figura; otro valor es un error. Sin la leyenda arriba
  se conserva la franja de arriba si el eje tiene unidad (`U/kV`), para que no pise las
  primeras marcas. Por omisión la página sale igual que antes, byte a byte. Renzo lo pidió
  configurable al comparar el visor (leyendas al costado) con el PDF (arriba).
- **Sin recuadros** (spec, de la figura, 2026-12-29): `"frame": "axes"` dibuja cada eje sin su
  rectángulo: la línea de la escala a la izquierda, el eje del tiempo por el cero (al pie si el
  rango no llega a cero) y, bajo el último eje, la línea con los números del tiempo; los ejes van
  más juntos (0,6 de línea en vez de 1,5). Con la leyenda a la derecha (`"legend_at": "right"`)
  la franja de arriba queda del alto de la unidad (1,1 de línea en vez de 2). En el report del
  ejemplo 1 las curvas crecen un 3 % solo sin recuadros, y un 8 % con la leyenda a la derecha.
  Sin recuadros y con la leyenda a la derecha, va solo la unidad (`kV` de `U/kV`, lo que sigue
  a la última barra), arriba de la columna de los números de la escala; si la marca de más
  arriba cae ahí, su número cede el lugar. `ms` va a la derecha del eje del tiempo, en la
  columna de las leyendas. Arriba no queda franja, el margen no se ensancha y las curvas
  crecen un 12 %. Renzo lo prefirió así, antes que la unidad encabezando la leyenda o junto
  al cero (que ensanchaba el margen).
  `report` los da con `--frame box|axes` y `--legend top|right|none`, que van a la spec que
  deja al lado; sin ellos, o con `box` y `top`, la spec y la página quedan como antes. Renzo
  ve más útil el estilo sin recuadros en la web, donde se quiere ver lo más posible en el
  alto de una ventana.
- **La ventana del report, en su spec** (2026-12-29): `report` elegía la ventana (tres ciclos
  antes del inicio de la falla a tres después del último cambio) y se la pasaba a `plot` como
  `--window`, sin escribirla: `plot --spec` sobre la spec dibujaba el registro entero. Ahora va
  en `"x": {"limits": [a, b]}`, en ms desde el trigger (o el inicio), y `plot --spec` dibuja la
  misma página byte a byte; las páginas de `report` no cambiaron.
  `"box"` es lo de antes y la página sale igual byte a byte; otro valor es un error. Renzo lo
  pidió para que quepa más en vertical.
- **Marcas del eje y** (spec, por eje): `"scale"` multiplica lo mostrado (V → pu) y las marcas se
  eligen redondas en esa unidad; `"ystep"` fija su separación en la misma unidad (0,5 pu).
- **Marcas de la secuencia de eventos** (spec, por señal digital): `"mark": true` marca todos
  sus cambios en la ventana; `"first"` solo el primero; `"rise"`/`"fall"` solo esos flancos. Cada
  marca va a la banda sobre las barras (`TRIP↑:0.2`, ms desde el trigger) y traza una línea
  punteada por todos los ejes, cortada donde cruzaría el texto de la banda.
- **Plano R–X** (`"x": {"column": "Zab_R"}` con `Zab_X`): con `--window` el eje x por columna
  toma solo las filas de ese intervalo de tiempo (la trayectoria de una impedancia durante la
  falla). Un valor muy fuera de `ylim` se recorta antes de dibujarse.
- **Ganancia por señal** (spec, por señal): `"gain": 2000` multiplica esa señal sola, antes de la
  escala del eje: refiere el secundario de un CT o de un CCVT a su primario, sobre la misma traza.
- **Eje x por columna** (spec `"x": {"column": "hz", "label": "f/Hz"}`): cada traza toma sus
  abscisas de esa columna de su propio registro — tablas que escribe un solver (un barrido en
  frecuencia de `ctp scan -o`, las corridas de un `study.store`). `"marker": "dot"` da la nube.
- **Distribución** (`"x": {"cdf": true}`): los valores de cada columna ordenados en x y en y la
  fracción de filas con un valor menor o igual (cuántas corridas alcanzan un pico).
- **Salida**: PDF/PNG/SVG (`Comtrader/draw/`, sin bibliotecas).
- **Cuántos puntos se dibujan** (2026-12-19): `--rate HZ|auto|full` en `plot` y `look`, o `"rate"` en el
  spec. Un registro simulado tiene miles de muestras donde la página tiene un punto, y todas iban al
  archivo: 110 MB el `look` de 0,4 s a 2 MHz con 21 canales.
  - `auto` (por defecto): las que la salida puede mostrar. De cada columna de 0,1 pt, la primera, la
    menor, la mayor y la última (un pico nunca se pierde), y de esas, las que se apartan más de 0,02 pt
    de la recta entre las que quedan; en un PNG, 1/8 de píxel. Todo punto dibujado es una muestra.
    Lo hace `draw::Context` al trazar, así que vale para toda curva. El mismo `look`: 0,6 MB.
  - `20k` (puntos por segundo): la menor y la mayor de cada 2/rate segundos, contados desde el inicio
    del registro: los mismos puntos con cualquier ventana. Solo en ejes de tiempo.
  - `full`: todas las muestras, para acercarse mucho en un PDF (o una ventana: `--window`).
- **El archivo PDF**: cada fuente con solo las letras usadas y sin las tablas que el PDF lleva aparte
  (cmap, name, OS/2, post); los flujos comprimidos con códigos de Huffman hechos para cada bloque.
- **`view`**: el visor interactivo, una página en el navegador (§14.1). Dibuja en la página, no con `draw/`.

### 14.1 El visor: `comtrader view`

**[hecho 2026-12-15]** Lo que `plot` y `look` no dan: mover la ventana, acercar, poner cursores
y leer valores. Es una página (un solo `.html`, `web/dist/comtrader.html`) que lleva dentro el
propio Comtrader compilado a WebAssembly (§14.2): la página **dibuja y pregunta**; quien lee los
registros, analiza y mide es el mismo código de la terminal. No hay un segundo analizador en
JavaScript, ni bibliotecas de terceros en la página.

- **Tres entradas, una página.** (1) `comtrader view` en un proyecto: sus registros.
  (2) `comtrader view FILE.cfg ...` fuera de un proyecto: esos archivos, sin crear nada en el
  disco. (3) La página abierta desde el disco (`file://`), sin servidor: se sueltan o se eligen
  los archivos (`.cfg` con su `.dat`, `.cff`, `.pl4`, `.cev`, `.inf` de PSCAD con sus `.out`, `.csv`, `.mat`) y quedan en la memoria de la
  página. Nada sale de la máquina en ninguno de los tres.
- **Read-only.** El visor nunca muta el proyecto: no selecciona canales, no escribe en el
  store ni en `history`. Lo hallado con el cursor se mide después con comandos; la página
  ofrece el comando listo para copiar (`comtrader phasor REFS --at T`). El sistema de archivos
  sigue siendo el bus entre el agente (muta con comandos) y el visor (reacciona): si el
  proyecto cambia mientras la página está abierta (`open`, `select`, `rm`, `align`), la página
  lo sigue sin recargar, y conserva lo elegido.
- **Qué muestra al abrir.** De cada registro, lo que da `analyze`: los tres voltajes y las tres
  corrientes de la falla (un panel por terna, fases a/b/c siempre en los mismos tres colores),
  los digitales que cambian (hasta 8), y las marcas de inicio, disparo y despeje como líneas
  punteadas con su rótulo en la banda del registro. Los demás canales se piden en el panel
  lateral; un canal conserva su color aunque se quiten otros. El eje x es el tiempo de
  proyecto (con el `offset` de alineación), así que dos registros alineados se ven alineados.
- **La salida de `analyze`, en la terminal o en la página** (2026-12-19). Es un solo cálculo:
  `analyze` imprime en la terminal; con `--save` además queda en `findings.jsonl`, y una página
  abierta sobre el proyecto lo toma sin recargar; `--web` es `--save` y abrir la página
  (`view REC`). Cada hallazgo guarda en `args` las opciones que lo repiten (los canales que tomó,
  `--z1`, `--z0`, ...), y la página lo vuelve a correr con ellas: el resumen y, desplegable, el
  mismo texto de la terminal. Puede haber varios por registro (los dos extremos de una línea): cada
  uno con su lugar, sacado de lo que sus tres voltajes tienen en común (`grid.B2`), y sus marcas;
  de los mismos canales vale el último. Sin ninguno guardado, la página corre `analyze REC` a secas.
- **El alto es de los paneles** (2026-12-19): se reparten el de la ventana según su peso; solo hay
  desplazamiento si alguno bajaría de 60 px. La tabla está apagada al abrir (*Table*) y va en una
  columna a la derecha.
- **La leyenda va al costado** (2026-12-21). La de cada panel analógico va en una columna a la
  derecha de los paneles, tan ancha como el nombre más largo (hasta 170 px): una línea por traza,
  con un trazo de su color. Antes iba dentro del panel, arriba, sobre las ondas. El alto queda
  para las ondas; lo que no cabe en un panel bajo se dice ("+2 more"). Los digitales conservan su
  nombre a la izquierda, junto a su fila: ponerlos en la columna de la izquierda los separaba de
  sus barras. Las patas de un convertidor (PWM) siguen con sus nombres como estaban.
- **Los digitales alternan dos tonos** (2026-12-21): una fila gris pizarra oscuro, la siguiente claro
  (`--digital`, `--digital-2`, uno por tema), para seguir cada barra hasta su nombre.
- **Sin recuadros** (2026-12-29), como `plot` con `"frame": "axes"`: cada panel analógico
  tiene la línea de su escala a la izquierda y el cero más oscuro; bajo el último panel va la
  línea del tiempo. Los paneles van a 6 px en vez de 12. La unidad (`kV`, `A`) encabeza los
  números de la escala, arriba, en vez de ir girada al costado; un número que caería ahí cede
  el lugar. Renzo lo pidió: en la web se quiere ver lo más posible en el alto de una ventana.
  Los digitales conservan sus filas y su título girado; las patas de un convertidor, su recuadro.
- **Un registro que no dice su frecuencia** (un `.pl4`): la página muestra la medida
  (50 / 60 Hz) y deja cambiarla; la elegida va a `analyze` y `phasor` como `--freq`.
- **Interacción.** Rueda: acerca sobre el puntero. Arrastrar: mueve la ventana; con mayúscula,
  acerca a la franja marcada. Doble clic o `f`: todo el registro. Botón *Fault*: la falla con
  su margen. Clic: cursor A; mayúscula-clic: cursor B; ambos caen siempre sobre una muestra.
  Flechas: mueven A una muestra (mayúscula ×10; alt, B). `Esc` quita los cursores.
- **Lectura.** Bajo el puntero, los valores de cada traza y los digitales en 1. La tabla (la
  vista accesible del gráfico) da por canal: el valor en el puntero, en A, en B, B − A, y del
  ciclo que termina en A el valor eficaz y el ángulo respecto del primer voltaje — los mismos
  números que `comtrader phasor ... --at A` (comprobado contra el nativo en `tests/viewer.js`).
- **Registros largos.** Cada canal lleva una pirámide de mínimos y máximos
  (`measure::Envelope`, bloques de 16, 256, ...): dibujar un millón de muestras cuesta lo que
  dibujar el ancho del panel, y la envolvente es exacta (ningún pico se pierde al alejar).
- **La barra** (2026-12-30). Primer cambio del aspecto de la página, que se quiere elegante
  y moderna sin dejar de ser ligera: solo CSS, sin fuentes ni bibliotecas. La barra dice tres
  cosas con tres formas: lo que se hace son botones (`Whole record`, `Fault`, y en vivo
  `Freeze` y `Save…`); lo que se muestra son fichas redondeadas que están puestas o no
  (`Scale to the window`, `RMS`, `Phasors`, `Sequences`, los cálculos propios, `Table`),
  teñidas con el acento cuando están puestas; y a la derecha lo que dicen los cursores y la
  página. Los grupos van separados por una línea corta. Una ficha es la misma casilla de
  antes (`input type=checkbox`, con su foco y su teclado), que no se ve: se ve su nombre.
- **Alto para las ondas** (2026-12-30). En la página falta alto y sobra ancho (Renzo): por
  eso la leyenda va al costado, y por eso lo que se pula no gasta alto. La tabla de valores
  (`Table`) va en la columna de la izquierda, bajo los canales, donde sobraba sitio: antes
  era una tercera columna a la derecha y le quitaba al gráfico unos 290 px de ancho (de 540
  a 829 px en una ventana de 1400). La columna es tan ancha como la tabla mientras está
  puesta, y la tabla no pasa del 55 % del alto: lo demás se desplaza. La barra quedó en 38 px (con las fichas se había ido a 44). Se probó la
  leyenda en una fila sobre cada eje, para dar a las ondas todo el ancho: se deshizo, porque
  gasta 20 px de alto por eje, que es lo que falta. Los gráficos quedan como estaban: la
  rejilla ya es tenue y los rótulos van en gris; su letra es la del motor, y cambiarla sería
  incrustar otra.
- **La barra en una ventana estrecha** (2026-12-30). Con 820 px de ancho la barra cortaba
  lo que no cabía (`Table` y el tema quedaban fuera de alcance), y con una corrida, que
  añade `Freeze`, la ventana y el disparo, antes aún. Ahora pasa a una segunda fila lo que
  no cabe (38 px más, solo entonces). Lo que dicen los cursores y la página toma el sitio
  que queda y nunca pide fila: se recorta con puntos suspensivos.
- **Matices de color** (2026-12-30, a pedido de Renzo). La página era de grises neutros.
  Tres matices, todos en CSS y sin gastar alto: (1) los grises tiran un poco al azul
  (fondo, líneas, texto secundario), en claro y en oscuro: los colores de las fases
  resaltan más sobre un fondo frío; (2) la marca lleva tres trazos con los colores de las
  fases, como la clave de una traza; (3) la tarjeta de la falla tiene al borde una franja
  con el color de las fases que tomó (BG: el de b; AB: el de a sobre el de b). Los colores
  de las trazas no cambian: son los de las figuras.
  Renzo precisó que hablaba de los paneles, y que busca algo elegante, moderno y ligero:
  (4) la columna de la izquierda (canales y tabla de valores) tiene un tono propio
  (`--panel`), algo más frío que el gráfico, que sigue blanco como el papel; la tarjeta de
  la falla y las cajas donde se escribe van sobre él en el blanco del gráfico, con un filo
  de un píxel. En oscuro es al revés: la columna es más oscura que el gráfico.
  Y pidió bordes, para algo que se vea industrial y robusto sin dejar de ser ligero:
  (5) los paneles son tarjetas (canales, tabla de valores, gráfico con sus pestañas), cada
  una con filo de un píxel y esquina pequeña, separadas 6 px sobre el tono de la página,
  algo más oscuro que ellas. Cuesta 14 px de alto (dos separaciones y dos filos); la barra
  bajó de 38 a 35 px para devolver parte: el gráfico queda con 821 px de alto donde tenía
  832 (ventana de 900). Dentro de otra página (`embed`) no hay tarjetas: ahí todo píxel es
  del gráfico.
  (6) Una sola esquina, y pequeña (Renzo: "borde redondeado, pero poco ángulo"). La página
  mezclaba siete radios (4, 6, 7, 8, 11, 12 y 14 px) y las fichas eran píldoras. Ahora hay
  dos, en variables: `--r` de 4 px para los paneles y lo que flota (la caja para soltar un
  registro, la etiqueta del puntero) y `--r-sm` de 3 px para lo que va dentro (botones,
  fichas, cajas de texto, la tarjeta de la falla, la fila bajo el puntero). Quedan aparte
  los círculos (el tema, el punto de la corrida) y las pestañas, que no tienen esquina. Con
  esquinas de instrumento las fichas ya no se distinguen de los botones por la forma: los
  distingue el tono al estar puestas.
  (7) La barra es el frente del instrumento (Renzo: "prueba el diseño que veas más pro;
  debemos tener algo mejor que RTDS"). Es oscura, azul pizarra, también en el tema claro:
  da peso y marca arriba sin gastar alto, y el gráfico blanco resalta bajo ella. Las fichas
  de un mismo tipo (`RMS`, `Phasors`, `Sequences` y los cálculos propios) van juntas en un
  bloque de segmentos, como las teclas de un instrumento: un filo entre dos y la esquina
  solo en los extremos; así se distinguen de los botones, que van sueltos. La ficha puesta
  es azul lleno con texto blanco. Dentro de otra página (`embed`) la barra sigue clara: esa
  página tiene sus colores. Los ejes del gráfico siguen sin recuadro (decisión del
  2026-12-29): no se tocaron.
- **Los cursores, cada uno de su color** (2026-12-30). Eran dos líneas negras con una letra.
  Ahora A es ámbar y B violeta (`--cursor-a`, `--cursor-b`; más claros en oscuro), y el
  color es el mismo en cuatro sitios: la línea y la bandera en el gráfico, la letra en la
  barra y la cabecera de su columna en la tabla de valores. Junto a la bandera va su
  tiempo (el del primero a su izquierda, el del segundo a su derecha) y, entre las dos, una
  línea de cota con la distancia en ms, si cabe. Donde el cursor cruza una onda hay un
  punto del color de la onda, sobre la muestra que se lee (la más cercana, la misma de la
  tabla). Los valores de cada onda no se escriben sobre el gráfico: taparían las ondas
  justo donde se mira, y están en la tabla, de la que el punto es la marca. Todo va en la
  franja que ya ocupaban las banderas: no gasta alto. Los colores llegan al motor en
  `colors.cursorA` y `colors.cursorB`; si no llegan, son los del texto, como antes.
- **Los canales en dos columnas** (2026-12-30, a pedido de Renzo). Con la tabla de valores
  puesta, la columna de la izquierda es tan ancha como la tabla y la lista de canales
  dejaba a su derecha un hueco. Ahora cada lista (analógicos, PWM, digitales) va en dos
  columnas cuando el panel tiene 400 px útiles o más: se lee bajando la primera y luego la
  segunda, y lo que antes pedía desplazarse se ve entero. Lo que el registro dice de sí
  (nombre, tarjeta de la falla, la caja para buscar) conserva su ancho. Con la tabla de
  los ejes (`Axes`) no: sus filas son tan anchas como sus casillas. Es CSS (`columns` y una
  consulta al ancho del propio panel); en el script solo cambia que cada lista va en un
  bloque suyo (`.chans`).
- **El tramo entre los cursores** (2026-12-30, a pedido de Renzo, tras mirar cómo mide el
  visor de Typhoon HIL: dos cursores y un panel con sus posiciones, la diferencia, mínimo,
  máximo, media y RMS; su manual no dice sobre qué tramo). Con A y B puestos, bajo la tabla
  de valores sale otra, `From A to B: 50.60 ms`, con el mínimo, el máximo, la media y el
  RMS de cada señal en ese tramo, y el tramo queda sombreado en el gráfico: lo que se mide
  se ve. Los números son los de `comtrader stats REC.CH,... --window A,B --metric
  min,max,mean,rms`, corrido en el motor de la página; el botón `Copy the command` da esa
  orden. No se duplica el cálculo: es `measure::stats`. Cada señal se mide sobre sus
  propias muestras del tramo (un registro con dos relojes no se remuestrea). Solo las
  señales del registro: ni lo que la página calcula (RMS, secuencias) ni una corrida
  mientras va. Va en otra tabla y no en más columnas porque cuatro columnas más harían la
  columna izquierda más ancha que el 46 % de la ventana, a costa del gráfico; apilada
  gasta alto de la columna izquierda (la lista de canales se desplaza), no del gráfico.
- **Los valores junto al cursor, con la tabla cerrada** (2026-12-30, probado a pedido de
  Renzo). Junto al punto de cada onda, su valor: del color de la onda, sobre un fondo casi
  opaco, en las cifras del eje (un eje en kV dice `187.8` donde la tabla dice `187784` V),
  cuatro cifras. Los de A a su izquierda y los de B a su derecha, como sus tiempos; si no
  caben, al otro lado; los que se pisarían se separan en vertical. Solo se escriben con la
  tabla de valores cerrada: abierta, dirían lo mismo dos veces y taparían las ondas sin
  dar nada; cerrada, dan la lectura sin gastar la columna izquierda. No hay control nuevo:
  la página lo pide en cada cuadro (`read`) y el motor devuelve cuántos escribió. Queda una
  reserva: con muchas ondas en un eje se apilan y dejan de estar a la altura de su punto.
- **Un cursor se mueve por su bandera** (2026-12-30). Arrastrar la bandera (la letra sobre
  el gráfico) lleva el cursor con el puntero, de muestra en muestra y sin salir de lo que
  se ve; el puntero cambia a ↔ sobre ella. Las tablas y la cota lo siguen mientras se
  mueve. Solo la bandera: arrastrar en cualquier otro punto, también en esa franja, sigue
  desplazando la ventana, y un clic sigue poniendo A (B con mayúsculas). Donde las dos
  banderas coinciden se toma B, que es la que se ve encima. Es lo que el visor de Typhoon
  HIL hace arrastrando el cursor entero; aquí el arrastre sobre las ondas ya era de la
  ventana y no se le quita.
- **Las columnas de la tabla, de ancho fijo** (2026-12-30, a pedido de Renzo). La tabla de
  valores medía lo que sus números: vacía, con el puntero encima o con los cursores tenía
  tres anchos distintos, y como la columna izquierda mide lo que la tabla, el gráfico se
  corría unos píxeles cada vez (se notaba al arrastrar un cursor). Ahora cada columna de
  cifras reserva el ancho de la cifra más larga que suele llevar (signo y seis dígitos; en
  el ángulo, signo, cuatro y el punto): la tabla mide lo mismo vacía que llena. Cuesta
  ancho: abierta y sin cursores, la columna izquierda es más ancha que antes (en una
  ventana de 1400 px, 630 px donde eran unos 440); con cursores, unos 25 px más. Sobra
  ancho y no alto, así que se paga. Queda un caso: un valor casi nulo que la página
  escribe con exponente (`-1.841e-10`) es más largo que lo reservado y ensancha la tabla
  mientras está; es cosa de cómo se escriben los números, no del ancho.
- **Sin registro** (2026-12-30). La barra es el nombre, `Open…` y el tema: lo que se muestra
  no tiene qué mostrar, y no se ve. El sitio donde se suelta un registro es un recuadro de
  línea cortada, al centro, con `Open…` como botón principal. El botón del tema es un
  círculo a medio llenar, dibujado en CSS. En la tabla de valores, la fila bajo el puntero
  se marca.
- **El panel lateral** (2026-12-30). Segundo cambio del aspecto: más aire (márgenes, filas
  de canal más altas, con fondo al pasar) y lo que concluyó `analyze` como una tarjeta: un
  bloque de fondo suave con una fila por hecho (su nombre a la izquierda, lo que es a la
  derecha); la primera fila, la falla, va más grande. El texto es el mismo de antes, en el
  mismo orden. `Axes` y los botones de frecuencia son fichas como las de la barra.
- **Los ejes, armados en la página** (2026-12-30). Quien mira decide qué señales van juntas.
  `Axes`, sobre los canales del panel lateral, hace de la lista una tabla: una fila por
  señal, una columna por eje de su registro (numerados desde arriba; mientras la tabla está
  abierta, cada eje del gráfico lleva su número en la esquina) y una última, `+`, para un eje
  nuevo, que va al final. Una casilla marcada dibuja la señal en ese eje (y la muestra si no
  estaba); desmarcada, la quita de ese eje, y al quitarla del último queda oculta. Una señal
  puede estar en varios ejes (Renzo, 2026-12-30): en la tabla de valores sigue siendo una
  fila, y se mide una vez. Se
  probó antes un número junto a cada canal y arrastrar el nombre sobre el gráfico: se quitó
  por la tabla, que se ve entera y no pide puntería (Renzo, 2026-12-30). Reglas:
  - Lo armado es un layout como el de una figura (`axisSet` toma lo que se ve, `axesNow`, y
    cambia una cosa), guardado en una pestaña propia (`S.mine[k].axes`): el primer cambio
    hace la pestaña con lo que se muestra, y `All` sigue siendo todo lo que se registró.
  - Cada señal conserva su color (el de su fase): el `slot` va con ella.
  - Un eje tiene señales de un registro. Puede tener de dos unidades: el eje las dice.
  - `Save layout…` descarga lo que se ve como spec de figura (`layoutSpec`): los ejes en su
    orden, cada señal `REC.CH` con su rótulo y su color de papel, la unidad como la muestra
    la página (`kV` desde 10 kV, con `scale`), y los digitales en un eje fino. Es el mismo
    archivo de `plot --spec` y de `view --spec`: no hay formato nuevo, y la página no
    escribe el proyecto. Soltado en la página, la arma otra vez igual.
  - **Falta**: los paneles de lo medido (RMS, fasores) no van al spec; el título de un eje no
    se edita en la página; los ejes no se reordenan (un eje nuevo va al final).
  `tests/viewer.js` lo comprueba, y dibuja el spec guardado con `plot --spec`.
- **Un layout: la figura de `plot --spec`** (2026-12-15). `comtrader view --spec FIG.json`
  (o un `.json` soltado en la página) dispone la página como esa figura: sus ejes analógicos son
  los paneles, en su orden, con sus señales, rótulos, colores, ganancias, escalas, límites y
  alturas. Sirve igual para registros y para una corrida en vivo, así que un mismo JSON da la
  vista de la corrida, la del registro y el PDF de `plot`. Una señal sin registro (`P.a.v`) es
  ese canal en cada registro mostrado; un grupo (`P.v`) son sus fases. El servidor relee el
  archivo cuando cambia y la página lo toma sin recargar; uno que no se puede leer se dice al
  arrancar (`--spec`), o en la página si se rompe después. Lo que solo la figura dibuja (RMS de
  un ciclo, fasores, R–X) queda en la figura.
- **Las páginas de un caso son tabs** (2026-12-19). Un store de CTP puede decir qué se mira junto
  (`"pages": [{"name": "Grid", "show": ["B2.v", "CB2.i", "CB2.a.closed"]}]` en su `meta.json`; en
  el caso, `record Grid { B2.v, CB2.i; CB2.closed; }`). La página pone un tab por cada una sobre
  las ondas, después de `All`, que muestra todo lo grabado (hasta 48 canales; el resto, en la
  lista). Cada nombre es un grupo, un canal o un digital: un panel por cada uno, en su orden, y los
  digitales abajo. Una señal que solo vale 0 o 1 (un disparo) lleva un panel bajo. Cambiar de tab no
  mueve la ventana ni los cursores, y cada tab recuerda lo que se eligió en él. La figura de
  `--spec` es un tab más (`Figure`). Un registro sin `pages` (un COMTRADE, un `.pl4`) no tiene tabs:
  la página es la de siempre. Es metadata, no layout: CTP no dice colores, escalas ni alturas.
- **Tabs hechos en la página** (2026-12-21). Con cualquier registro abierto, la barra de tabs
  está: `All`, las páginas del caso y `Figure` si las hay, los tabs hechos aquí y un `+`. El `+`
  hace un tab con lo que se muestra en ese momento y pide su nombre sobre el mismo tab (Enter lo
  deja, Escape no); luego se eligen sus canales en el panel lateral, de un registro o de varios:
  un tab por registro es uno de esos casos. Doble clic o F2 lo renombra; su × o Supr lo cierra.
  Guarda lo elegido como un tab de un caso. Viven en la página: no se escriben en el proyecto ni
  van en un enlace.
- **Enlaces.** `?t0=&t1=` la ventana (o `fault=1`), `a=&b=` los cursores, `tab=Grid`, `show=REC.CH,...`,
  `hide=...`, `autoy=1`, `freq=60`: un enlace muestra lo mismo a quien lo abre.
- **El servidor** (`Comtrader/app/CommandsView.cpp`) es mínimo y no calcula nada: HTTP escrito
  a mano sobre sockets POSIX, solo en `127.0.0.1` (puerto 8765 o el siguiente libre; `--port
  0`: cualquiera), solo `GET`, una clave al azar por corrida en la dirección que imprime,
  comprobación del `Host`, y una lista cerrada de archivos: los de `.comtrader/` y los
  archivos de origen de cada registro. `/` la página; `/api/manifest` qué hay;
  `/api/file?path=` un archivo de esa lista; `/api/wait?v=SELLO` responde cuando el proyecto
  cambia (espera larga, 25 s). La página copia esos archivos a la memoria del motor, en las
  mismas rutas del disco: los nombres de registro y los comandos son los de la terminal.
  Desde otra máquina, por túnel SSH (`ssh -L`); no hay `--listen` a la red.
- **`view` en Windows** (2026-12-21): el mismo servidor sobre Winsock (`WSAStartup`,
  `closesocket`; el navegador se abre con `start`). El modo en vivo no: su anillo es memoria
  compartida POSIX. Las rutas: el manifiesto las da con `/` (`C:/datos/falla.cfg`) y dice
  `"paths":"windows"`; la página entonces toma, en su motor, `\` como `/` y una unidad (`C:`)
  como un directorio en la raíz (`/C:/...`), dondequiera que aparezca en la ruta: así un
  registro abierto como `C:\datos\falla.cfg` o `..\datos\falla.cfg` se lee en la página tal
  como `session.json` lo nombra. Un archivo abierto con nombre relativo se lista en el
  directorio del proyecto (antes, en cualquier sistema, la página lo ponía en la raíz y
  `select` en la página fallaba con "cannot open").
- **Límites de hoy.** La página copia todos los archivos del proyecto al abrir (un store
  enorme tarda). Un COMTRADE pasa por texto camino al store (herencia del lector): 2 millones
  de muestras × 6 canales tardan ~18 s en la página y ~27 s en el nativo de depuración; después
  cada comando es inmediato (el store ya escrito no se vuelve a leer del archivo).

**El PWM no es un digital de relé** (2026-12-19). Las filas de barras se pensaron para contactos: pocos
cambios, y lo que importa es cuándo. Una válvula que conmuta miles de veces por segundo sale ahí como
una barra maciza. Se dibuja por pierna, un panel por convertidor (`measure/Pwm`):
- **De lejos**, el ciclo de trabajo de cada pierna en el período alrededor de cada instante: la
  moduladora, con la saturación a la vista y un hueco donde está bloqueada.
- **De cerca** (más de 14 píxeles por período), la onda de cada pierna: alta con `up` cerrado, baja con
  `dn`, en el medio con ninguno; en rojo, los dos cerrados por más de un par de pasos.
- Es PWM lo que cambia 40 veces o más, a 200 Hz o más; las piernas se forman por el nombre (`up`/`dn`,
  `top`/`bot`, `hi`/`lo`…). `events --json` las da en `pwm`. **[abierto]** que CTP declare las piernas en
  el registro, en vez de deducirlas; y lo mismo en `look` y `plot`.
- **En vivo** las compuertas llegan como canales 0/1 del anillo: la página busca las piernas en los primeros
  segundos (`ct_pwm`: 0 o 1 exactos en más de la mitad de las muestras; también `GHA`/`GLA`) y las dibuja desde
  las muestras de la ventana. Un valor entre 0 y 1 es la parte de la muestra en que la señal valió 1
  (`--parts` de OpenHIL), y da el instante del cambio. Congelada, la captura conserva sus piernas.
- El `K.closed` de CTP es la *conducción* de la válvula, diodo incluido, no la orden de su compuerta:
  el tiempo muerto no se ve en él.

**El zoom vertical** (2026-12-19) es de un panel; el del tiempo, de todos: voltios y amperios no
comparten escala. Sin modos ni botones: shift y arrastrar elige un tramo de tiempo, y si el arrastre
también sube o baja (más de 12 píxeles) es una caja; la rueda y el arrastre sobre los números del eje
cambian ese panel; doble clic en el eje le devuelve su escala, y en el gráfico (o `f`), todo. Un panel
así lo dice en una esquina, para que no se lea mal una amplitud, y manda sobre *Scale to the window*.
Digitales y PWM no lo tienen: su escala es fija.

**La fluidez** (2026-12-19). La meta es 60 cuadros por segundo moviendo el registro entero. El costo
no depende de las muestras sino de los píxeles, y ahí se atacó: las barras por columna se pintan de a
16 píxeles, la cuadrícula y las ondas cuadradas como rectángulos (no como una figura del tamaño del
panel), los mínimos y máximos en bloques de 8, e instrucciones vectoriales (`-msimd128`). En una
pantalla de muchos píxeles, si el equipo no alcanza, *mientras la ventana se mueve* se dibuja con la
mitad a lo ancho y al soltarla se dibuja entera; el que alcanza no lo nota.

### 14.2 El motor en la página (WebAssembly)

**[hecho 2026-12-15]** Con Emscripten, la biblioteca y los comandos se compilan a un solo
módulo (`comtrader_engine.js`, con el `.wasm` dentro; `web/build.js` lo escribe en la página).

- **La página habla con el motor como un agente con el comando.** `ct_run` recibe los
  argumentos de un comando y devuelve su salida: `analyze --json`, `phasor --json`,
  `channels`, `events`, `open`, `init`... sobre un proyecto que vive en el sistema de archivos
  en memoria del módulo. Los lectores no se reescribieron: leen "archivos" como siempre.
  El contrato `--json` (§11) es entonces también el contrato entre la página y el motor.
- **Un camino rápido para las muestras** (`Comtrader/wasm/Api.cpp`): `ct_column` deja un canal
  en memoria con su envolvente; `ct_data` da sus muestras sin copiarlas; `ct_envelope` las
  columnas mín/máx de una ventana. `web/engine.js` lo envuelve para la página y para node.
- **El dibujo es del motor** (2026-12-17, `Comtrader/view/Scope.cpp`). La página le da la
  escena (paneles, trazas, colores del tema, marcas) cuando cambia y, en cada cuadro, la
  ventana, los cursores y el puntero (`ct_view_scene`, `ct_view_frame`); el motor dibuja con
  `draw/` (el mismo rasterizador de `plot`, la misma fuente) y devuelve los píxeles RGBA y
  dónde quedó cada panel. JavaScript queda como pegamento: eventos, el panel lateral, la
  lectura de archivos y del anillo, `putImageData`. Paneles y trazas se guardan dibujados:
  mover el puntero solo dibuja encima los cursores y la línea del puntero (~1 ms). Con más
  muestras que columnas, cada columna de pantalla es una barra del mínimo al máximo
  (`fill_bars`, que el rasterizador pinta por columnas de píxeles), como un osciloscopio.
  Las muestras de una corrida en vivo también viven en la memoria del motor
  (`ct_live_new`, `ct_live_set`): la página las escribe ahí y el motor las dibuja.
- **Fuera del motor:** `view` (es quien sirve la página) y `capture` (lee el anillo de una
  corrida en el computador que la corre). `plot` sí está (desde 2026-12-17, `draw/` sin
  bibliotecas): la misma figura que el nativo, byte a byte. `locate` también (2026-12-29):
  hasta entonces quedaba fuera; Renzo lo pidió para el demostrador, donde el agente de la
  página debe poder localizar una falla.
- **Mismas respuestas que el nativo**: `tests/engine.js` corre el motor en node y compara el
  JSON de `analyze`, `channels` y `soe` con el del comando nativo (COMTRADE, `.pl4`, `.cev`, CSV, PSCAD, PowerFactory),
  y el de `locate` en un proyecto (los cuatro métodos de un terminal sobre el ejemplo 1),
  a 1e-9.
- **Compilar.** El nativo no necesita Emscripten: toma la página ya hecha de `web/dist/` y la
  lleva dentro del binario (como las fuentes). Rehacerla:
  `emcmake cmake -S . -B build-wasm -DCMAKE_BUILD_TYPE=Release && cmake --build build-wasm`,
  y luego compilar el nativo otra vez. `ctest` en `build-wasm` corre `engine`, `viewer` y `demo`
  (abren la página en un Firefox sin ventana, `tests/web/bidi.js`, y la manejan).
- **[hecho 2026-12-21] El demostrador: una terminal junto al visor.** `web/build.js --demo` arma
  `build-wasm/demo/index.html` (no va en el repositorio: es lo que se publica) con
  `web/demo.html`, `web/demo.css`, `web/terminal.js`, el mismo visor y el registro de
  `examples/1-comtrade` dentro. Al abrir, la terminal muestra `comtrader init` y `comtrader open
  sel421_ag_fault.cfg --as sel` corridos, y comandos para probar con un clic. Lo escrito corre en
  el motor (`ct_run`) sobre el proyecto en memoria; la terminal parte la línea como un shell
  (comillas, `\`), con historial, Tab y Ctrl-C, y solo corre `comtrader` (más `ls` y `clear`).
  Después de cada comando compara los archivos del proyecto (tamaño y hora): si cambiaron, el
  visor lo lee otra vez (`comtraderViewer.follow`), como sigue un proyecto con `view`. `view
  [REC...]` dice qué registros muestra el visor (y `--spec`). Lo que un comando escribe fuera
  de `.comtrader/` (un PDF, un COMTRADE) aparece como enlace para descargar. Un registro soltado en
  la página se escribe en el directorio y la terminal corre, a la vista, `open` y `view`.
  `tests/demo.js` compara el texto de `phasor`, `soe --summary` y `analyze` con el del nativo.
- **[abierto]** En la página, `phasor`, `export`, `samples` y otros no piden `select` después de
  `open`: el visor ya guardó todos los canales en el proyecto. En una terminal sí lo piden
  (`impedance`, `soe` y `report` no). Por eso los comandos que el demostrador sugiere son de los
  que funcionan igual en los dos.
- **[hecho 2026-12-29] Un catálogo de comandos.** Las preguntas grabadas muestran a un agente;
  quien sabe de protecciones quiere probar los comandos él mismo. Al inicio, "more commands, by
  topic" imprime en la terminal unos veinte comandos sobre `sel`, por tema (el registro, sus
  digitales, medidas, la falla, figuras, exportar), cada uno con una línea de lo que hace; con
  un clic corre como escrito y la flecha arriba lo trae para cambiarlo. Los de la falla suponen
  una línea (Z1 47,6 Ω a 84°, Z0 113 a 77°, 100 km) y lo dicen en el título. Las medidas
  empiezan con `select`, para que también sirvan copiadas a una terminal. Quedan fuera los de dos
  registros (`align`, `compare`, `locate` de dos extremos): pedirían cargar más registros en la
  página. `tests/demo.js` hace clic en cada uno y falla si alguno da error.
- **[hecho 2026-12-29] Qué probar en un registro soltado.** Después de `open` y `view`, la
  terminal imprime "On REC, try:" con comandos escritos con los canales de ese registro: corre
  `analyze --json` sin mostrarlo y toma sus voltajes, corrientes, falla, lazo y el ciclo de la
  falla (`phasors.during.t`). Sugiere `analyze` (con el tipo, el inicio, si evoluciona y el
  despeje), `soe --summary` si hay digitales, `phasor` y `impedance` en ese ciclo (sin línea: sin
  compensación; si el lazo mira atrás, lo dice), `report` y `look`. Sin falla, `info` y
  `analyze`; si `analyze` no halla tres voltajes y corrientes, `channels`. Nada sale de la
  página. Probado con los registros de los ejemplos 2, 3 y 5 y un CSV sin fases.
- **[hecho 2026-12-29] Install, en la terminal.** El botón de la bienvenida ya no abre el README
  en otra pestaña: imprime el texto para dárselo al agente propio, con Copy (el mismo del final
  de la sesión grabada), y debajo el enlace al README para instalarlo a mano. Con clic del medio
  sigue abriendo el README.
  El texto termina pidiéndole al agente que lea el script de instalación antes de correrlo y
  diga si algo parece inseguro (idea de Renzo): así lo baja, lo lee y recién lo corre, en vez de
  pasarlo directo a un shell. El README dice lo mismo, con el mismo texto.
- **[hecho 2026-12-29, la parte de la página] Dos preguntas a un agente.** El orden que pidió
  Renzo: comandos sugeridos sin límite (catálogo, registro soltado), luego dos preguntas a un
  agente, luego solo comandos. La página, armada con `--agent URL` (en CMake
  `-DCOMTRADER_AGENT_URL=...`), muestra un cuadro "Ask about the records here (2 questions
  left)" y dice antes qué sale: la pregunta y el texto que imprimen los comandos del agente, no
  las muestras. Sin `--agent` no hay cuadro y la política de la página (`default-src 'none'`)
  no deja enviar nada; con él, `connect-src` permite ese origen y ningún otro.
  - El agente corre sus comandos en la página, como escritos y a la vista; el visor los sigue.
    La primera pregunta lleva la salida de `comtrader status`; la segunda sigue la misma
    conversación. Cada respuesta del comando va como `tool_result`, cortada a 12 000
    caracteres; doce vueltas por pregunta como máximo.
  - Protocolo con el servicio: `POST URL` con `{visitor, messages}` (el visitante es un número
    al azar guardado en `localStorage`) → `{message, left}` o `{error, left}`. `message` es el
    de la Messages API (bloques, `stop_reason`); la herramienta es `comtrader` con entrada
    `{args: "analyze sel"}`. Con `left` en 0 la página ofrece el texto para instalar con el
    agente propio.
  - `tests/agent.js` lo prueba contra un servicio que hace de agente (corre `analyze`, responde
    con lo que leyó), con el límite de dos: el tercero, enviado igual, lo rechaza el servicio.
  - **[pendiente]** El servicio real, fuera de este repositorio o en un directorio aparte: guarda
    la clave de API (nunca en la página), las instrucciones del agente, la herramienta y el
    modelo (por omisión Claude Opus 5.6), cuenta las preguntas por visitante y por IP (una
    pregunta es un mensaje del usuario con texto, no un `tool_result`), limita las vueltas y
    el gasto del día (USD 5) y responde con CORS solo al origen de la página publicada. Lo
    aloja Renzo con su clave.

### 14.3 En vivo: el anillo de OpenHIL (BORRADOR v1)

**[hecho 2026-12-15, primera versión]** `comtrader view --live NAME` muestra una corrida de
tiempo real mientras ocurre. La frontera es la acordada (OpenHIL ↔ Comtrader por memoria
compartida): OpenHIL escribe cada paso resuelto en un anillo (`hil/drivers/shm.c`, formato en
su `hil/ring.h` y su DESIGN §3b); Comtrader lo lee con su propio lector, escrito desde esta
especificación (`Comtrader/app/LiveRing.hpp`), no desde el código de OpenHIL. OpenHIL no sabe
nada de páginas ni de Comtrader.

- **El anillo** es un objeto POSIX de memoria compartida, `/dev/shm/openhil.<NAME>` en Linux.
  Little-endian, cada campo en su alineación natural:

  ```
  0     cabecera, 256 bytes
          0  char[8]  "OHILRING"        32  f64  dt (s entre tramas)
          8  u32  versión = 2           40  f64  frecuencia del sistema, Hz (0: no dicha)
         12  u32  header_bytes          48  i64  epoch_ns: CLOCK_REALTIME en la trama 0 (0: no dicho)
         16  u32  canales N             56  u64  run: otro número en cada arranque
         20  u32  palabras de estado W  64  char[64] nombre del caso
         24  u32  capacidad (2^k)      128  u64  head: tramas escritas (atómico)
         28  u32  slot_bytes           136  u32  estado: 1 corriendo, 2 terminado
  256   N × 128 bytes: char[48] nombre ("BUS.a.v", "LD.a.i"), char[8] unidad, u32 tipo, u32 0,
                   char[48] grupo ("BUS.v"), char[8] miembro ("a"), char[8] conjunto ("ac3")
  header_bytes (múltiplo de 4096)
        capacidad × slot { u64 trama; f64 valor[N]; u64 estado[W] }     slot_bytes = 8 + 8N + 8W
  ```

  Cada canal dice lo que es con los nombres del caso (§5.3): su nombre, su unidad, su tipo (el
  de CTP: 0 tensión de nudo, 1 tensión de rama, 2 corriente de rama, 3 TACS, 4 MODELS,
  5 máquina) y, si es de un grupo, el grupo, su miembro y el conjunto (`ac3`: las fases a, b,
  c). La página toma de ahí las ternas de la corrida, y un layout que nombra `BUS.v` encuentra
  sus fases; el registro congelado lleva esos `groups` en su `meta.json`.

  La trama `k` está en el slot `k % capacidad`; su tiempo es `k·dt`. **Un escritor, que nunca
  espera**: llena el slot y luego publica `head = k + 1` (una copia y un store atómico; sin
  llamadas al sistema ni memoria nueva: cabe en el lazo de tiempo real). **Lectores que el
  escritor no ve**: toman `head`, copian, vuelven a tomar `head`; una trama copiada vale si su
  slot dice `k` y `k + capacidad > head`. El escritor crea un objeto nuevo en cada arranque
  (desenlaza el anterior, nunca lo redimensiona): un lector que ve `terminado`, o ninguna
  trama por un rato, vuelve a abrir el nombre. `W = 0` hoy: las palabras de estado
  (digitales por muestra) tienen su lugar en la trama y llegan con el camino de entradas.
- **El servidor** suma dos direcciones (misma clave, mismo `Host`, solo lectura):
  `/api/live/info` (qué corrida es: nombre, `dt`, frecuencia, canales, `run`, estado; si aún
  no arrancó, `ok:false` y la página espera) y `/api/live/stream?back=S`: las tramas desde
  `S` segundos atrás y luego las que van llegando, como una respuesta HTTP que no termina
  (la página la lee con `fetch`; no hace falta WebSocket). Bloques de 40 bytes de cabecera
  (`u32 "OHB1"`, `u32 n`, `u64 primera`, `u64 run`, `u32 estado`, `u32 N`, `u32 W`, `u32 sello`: 0 en el anillo, §20.13) y
  `n` filas (`f64 × N`, `u64 × W`), unos cincuenta por segundo; uno vacío por segundo si no
  llega nada. `primera` que no sigue al bloque anterior, u otro `run`: se saltaron tramas (la
  página llegó tarde, o el programa volvió a arrancar).
- **La página, mientras corre, es un osciloscopio**: el último tramo (20 ms … 10 s, por
  defecto 6 ciclos) que avanza con la corrida; un panel por unidad; la rueda cambia el largo
  de la ventana; `f` o doble clic vuelve a tomar la escala. Las tramas viven en la página (hasta
  un minuto u ocho millones de valores); el motor no interviene.
- **La escala vuelve sola** (2026-12-29): crece en el acto con lo que llega, y si la ventana de una
  columna se queda dos segundos bajo la mitad de lo que su escala guarda, la escala vuelve a lo
  que la ventana muestra. Antes solo volvía con `f`: tras una falla las corrientes quedaban en
  la escala de la falla (±4500 A) y la carga (±650 A) era una línea. Se mira diez veces por
  segundo; con escala puesta a mano no cambia nada.
- **kV en el eje, no 150k** (2026-12-29): la corrida da sus voltajes en V y el eje decía "V" con
  150k, 100k; un registro en kV dice "kV" con 150, 100. Ahora el visor (`view/Scope.cpp`), si la
  unidad es una base sin prefijo (V, A, W, VA, var, ohm) y el eje llega a diez mil, pone el
  prefijo en la unidad (kV, MV) y los números van sin él. Lo mismo para un registro en V (un
  .pl4). Las corrientes bajo diez mil siguen en A, en números enteros (4000). Una unidad
  que no es de esas (pu, %, kV ya con prefijo) sigue con el sufijo en los números.
- **Al terminar la corrida, el análisis** (2026-12-29): cuando el anillo dice que la corrida
  terminó y la página la seguía, la página se congela sola: lo que tiene pasa a ser un registro
  que el motor lee, como con espacio, con sus marcas (inicio, despeje) y la falla encuadrada si
  la halla. La barra dice "the run ended at T". Una vez por corrida: seguida otra vez a mano, la
  misma corrida terminada no se congela de nuevo. Si arranca otra corrida, la página la sigue
  sola. Congelada a mano, nada cambia: la corrida sigue sin la página. `tests/viewer.js` lo ve
  en la primera corrida (llega hasta el fin) y en una segunda con falla a 1,0 s (la halla y la
  muestra, de 0,94 a 1,18 s); la tercera la sigue sola.
- **Congelar** (botón o barra espaciadora): el tramo que la página tiene se escribe como un
  **store** en la memoria del motor (columnas `.f64`, `meta.json` con su tiempo de corrida,
  sus estadísticas y la hora de su primera muestra) y se abre: desde ahí **es un registro como
  cualquier otro** — `analyze` encuentra la falla, los cursores dan valores y fasores, con el
  mismo código. *Run* lo descarta y vuelve a seguir la corrida desde donde va. *Save…* lo
  saca de la página como un COMTRADE de un archivo (`.cff`, float32), con el `export` del motor.
- **El RMS de un ciclo, en vivo y en un registro** **[hecho 2026-12-30]**: la casilla *RMS*
  (`?rms=1`) agrega, debajo de cada panel de tensiones o de corrientes (unidad V o A, con o sin
  prefijo), un panel con el RMS del último ciclo en cada muestra, de los mismos canales y con sus
  colores, desde cero. Lo calcula el motor con `measure::cycleRms`, que es lo que dibuja
  `"transform": "rms"` en una figura (`plot` ahora llama a la misma función): de un registro,
  una columna hecha una vez (`ct_rms`); de una corrida, una columna en vivo que se completa con
  cada tanda de tramas (`ct_live_rms`), y que se desplaza y escala como las demás. Congelado el
  tramo, el panel pasa a ser el del registro, con los mismos números. Necesita la frecuencia del
  lugar (la del anillo o la que se da en *Channels*); sin ella lo dice y no dibuja. No hay nada
  antes del primer ciclo entero (NaN: la traza empieza ahí). **Falta**: que un layout con
  `"transform": "rms"` se respete en la página.
- **Los fasores del último ciclo, en vivo** **[hecho 2026-12-30]**: con la tabla abierta y la
  corrida andando, las columnas de RMS y ángulo (que con un registro son las del ciclo que
  termina en el cursor A) dan el fasor del último ciclo de cada canal mostrado, cinco veces por
  segundo. Lo mide el motor (`ct_phasor`: `measure::phasor`, lo mismo que `phasor --at`) sobre
  la columna en vivo; los ángulos, desde la primera tensión mostrada (o el primer canal), como
  en el cursor, y la tabla dice cuál. Un canal sin señal (una corriente que se cortó) da su RMS
  y ningún ángulo. Al congelar vuelven a ser los del cursor.
- **Fasores y secuencias como trazas, en vivo y en un registro** **[hecho 2026-12-30]**: las
  casillas *Phasors* y *Sequences* (`?phasors=1`, `?seq=1`) agregan, debajo de cada panel de
  tensiones o de corrientes, el módulo (RMS) y el ángulo del fasor de cada canal, y los de las
  secuencias positiva, negativa y cero de cada terna (nombradas como sus canales, con 1, 2 o 0
  donde difieren). Reparto del trabajo: **la simulación manda las ondas y nada más; quien mira
  decide en la página qué quiere medir, y lo calcula Comtrader en su computador**. Lo que deba
  entrar al lazo de la simulación es un modelo del simulador, no de Comtrader. El cálculo es el
  de `phasor --series` (`measure::phasorSeries`, filtro coseno), muestra a muestra: el motor
  hace una vez los fasores de cada canal para las muestras recién llegadas (`ct_live_fresh`) y
  de ellos saca cada columna (`ct_live_measured`; de un registro, `ct_measured`, una columna
  hecha una vez, a unos 64 fasores por ciclo si el registro muestrea muy rápido). Los ángulos
  van desde la primera tensión mostrada del registro (o su primer canal) y el panel lo dice;
  no hay ángulo (NaN) donde la magnitud o la referencia están bajo una milésima de la escala
  de su canal. Un ángulo sigue al de la muestra anterior, para que uno parado en 180° sea una
  línea y no un peine entre 180 y -180: se sale hasta 20° de un extremo antes de entrar por el
  otro (el panel va de -200 a 200). En la tabla, la fila del módulo de cada secuencia da
  módulo y ángulo del último ciclo (en vivo) o del ciclo que termina en el cursor A.
  **Falta**: frecuencia, potencias e impedancias como trazas; un diagrama fasorial; y
  cálculos a medida (abajo).
- **Dónde vive cada cosa** (acordado 2026-12-30, por hacer lo que no está): el visor sigue
  siendo una página; no hay programa de escritorio (pediría instalador y código de ventanas
  por sistema, y sería de un solo usuario). La máquina donde corre la simulación es, en el caso
  normal, autosuficiente: un PC con disco y potencia que tiene el simulador, `comtrader` y
  Emscripten, compila la página y la sirve. Quien mira abre un navegador y no instala nada;
  lo que mide lo calcula su computador. **Cálculos a medida**: se escriben en C++ y se
  recompila la página en esa máquina (no durante una corrida: compilar ocupa núcleos); no hay
  lenguaje de expresiones.
  **[hecho 2026-12-30]** La interfaz es `Comtrader/calc/Calc.hpp`: un cálculo deriva de
  `comtrader::Calc`, dice su nombre, sus entradas y sus salidas con unidad (`describe`), y
  avanza una muestra por llamada (`step`); lo que deba recordar lo guarda en sí mismo, y
  `start` lo reinicia. Se registra con `COMTRADER_CALC` y se deja en `calcs/` o en una
  carpeta fuera del repositorio (`-DCOMTRADER_CALCS=...`): CMake compila esos archivos dentro
  del programa y del motor de la página, sin tocar el visor ni los comandos. Para el autor hay
  `comtrader::Phasor` (el estimador de `phasor --series`, muestra a muestra:
  `measure::SlidingPhasor`) y `comtrader::Rms`. En la terminal, `calc --list`, `calc NAME
  REC.CH,... [--at T | --series [--as P]]`, y el nombre solo también es el comando; así se
  prueba con g++ y con números antes de compilar la página. `calc --check` corre al terminar
  de enlazar y detiene la compilación si un nombre choca con un comando o está mal formado.
  En la página, cada cálculo tiene su casilla (`?calc=NOMBRE`): el de una entrada se aplica a
  cada canal mostrado y el de tres a cada terna; sus salidas van en un panel por unidad, y en
  la tabla, que en vivo da su último valor. De una corrida el motor guarda una instancia por
  cálculo y le da las muestras en orden, una vez cada una (`ct_live_calc_step`); al empezar
  otra corrida la instancia empieza de nuevo. `calcs/unbalance.cpp` es el ejemplo y la prueba.
  **Falta**: cálculos con otro número de entradas en la página (hoy solo por la terminal), que
  pide elegir los canales a mano; comandos libres del usuario (un registro adentro, una
  respuesta afuera), con el mismo registro; y anotar en lo que produce un cálculo su versión.
- **[hecho 2026-12-30] Un fasor por muestra sin sumar el ciclo cada vez.** Con todo marcado
  (RMS, fasores, secuencias y un cálculo: 32 columnas derivadas de 6 canales) la página seguía
  una corrida a 20 kHz, pero a 50 kHz dibujaba 1,7 cuadros por segundo y a 100 kHz no llegaba
  al final: cada fasor sumaba su ciclo entero, y el costo crecía con el cuadrado de la
  frecuencia de muestreo. Ahora, cuando se pide un fasor en cada muestra (`phasorSeries` con
  paso 1 y `SlidingPhasor`), la salida de los filtros se desliza: la de la muestra `m` es la de
  `m - 1` girada un paso, más la muestra que entra y menos la que sale. Se rehace con las sumas
  una vez por ciclo, para que el redondeo no se acumule, y en cada muestra mientras falte
  alguna del ciclo. `tests/phasor_sliding.cpp` lo compara con las sumas (falla con componente
  continua, armónicos, corriente que se corta, muestras faltantes, 66,7 muestras por ciclo):
  coinciden a 1e-13 de la corriente de falla. Con paso mayor que 1 (`phasor --series`, las
  trazas de un registro) el camino es el de antes.
  Medido en una máquina virtual de 4 núcleos (Xeon a 2,1 GHz), la página en Chromium sin
  ventana, corrida de `tests/ring_writer.cpp` con 6 canales y todo marcado:

  | muestreo | tramas | perdidas | cuadros/s | atraso mediano | atraso p99 |
  |---|---|---|---|---|---|
  | 4 kHz, 8 s | 32 000 | 0 | 58 | 11 ms | 29 ms |
  | 20 kHz, 8 s | 160 000 | 0 | 56 | 10 ms | 29 ms |
  | 50 kHz, 8 s | 400 000 | 0 | 51 | 10 ms | 20 ms |
  | 100 kHz, 8 s | 800 000 | 0 | 43 | 8 ms | 29 ms |
  | 100 kHz, 40 s | 4 000 000 | 0 | 55 | 8 ms | 30 ms |

  El atraso es el del cuadro respecto de la última trama recibida, sobre el mejor cuadro de la
  corrida. En la de 40 s lo retenido llega a su tope (1,17 millones de tramas) y se descarta lo
  más viejo 17 veces: cada vez un cuadro de unos 60 ms; el motor ocupa 599 MB y no crece. Al
  terminar la corrida, pasar lo retenido a registro con todo medido toma 2,6 s (800 000
  tramas), una sola vez. Dibujar un cuadro (14 paneles) toma 0,7 ms. El cálculo de ejemplo
  avanza 13,7 millones de muestras por segundo en el programa y 9,7 en la página, igual a 4 kHz
  que a 1 MHz. **Falta**: medirlo en un navegador con ventana y en una máquina de usuario, con
  más canales, y con CTP como origen en vez del escritor de prueba. **Una máquina limitada** (sin disco para
  Emscripten, o que ni siquiera pueda servir una página) es un caso aparte, por conversar:
  la página se puede compilar en otra parte, porque es un solo archivo.
- **Las páginas del caso** (2026-12-19): el anillo trae, en el lugar libre de su cabecera (176/180),
  un texto con los `record NAME { }`; `/api/live/info` los da en `pages` y son los mismos tabs que
  los de un registro.
- **Dentro de otra página** (`?embed=1`: la ventana de OpenHIL, `hil console`): sin nombre, ni
  *Open…*, ni tema, y los canales detrás de un botón. Esa página pide por `comtraderViewer`:
  `goTo(t)` (congela y pone el cursor), `showSignal(nombre)`, `hasSignal(nombre)`.
- **Probado** sin OpenHIL (`tests/ring_writer.cpp` escribe un anillo desde la especificación:
  `view_serve` y `viewer` lo usan) y con OpenHIL (Energ500 a 2 kHz en lazo, sin tramas perdidas).
- **Falta**: disparo (congelar solo, con pre y post-disparo); capturar desde la terminal
  (`comtrader open` de un tramo del anillo, que sí quedaría en `history`); digitales en vivo
  (palabras de estado); superponer la corrida a un registro de referencia; desde otra máquina
  todavía no (el anillo es local): llegará por el protocolo de OpenHIL, §14.4.

### 14.4 La página de la corrida: formas de onda, capturas, estado (BORRADOR)

**[propuesta 2026-12-15, corregida 2026-12-16]** Comtrader lee, analiza y grafica registros; **no
conoce el circuito**, porque puede no haberlo (el COMTRADE de un relé), ni manda sobre la
corrida. Cada proyecto tiene su página y lo que sabe:

| | sabe de | su página |
|---|---|---|
| CTP | el circuito: niveles, puertos, fases | el circuito por hojas, sin datos o con los de una corrida (CTP docs/sld.md §3.7) |
| OpenHIL | la corrida en tiempo real | la corrida y sus órdenes: `hil set` (hecho), y la ventana `hil console`: las consignas, el estado, esta página incrustada y, después, las hojas de CTP (su DESIGN §3c-3e) |
| Comtrader | registros: canales con nombre, unidad, grupo | formas de onda, capturas, análisis |

**El contrato entre las tres páginas son los nombres de los canales** (§5.3: `pl[1].Lf.a.i`,
grupo `pl[1].Lf.i`) y los enlaces que la página ya entiende (§14.1): un clic en un elemento de
la consola o de la página de CTP abre esta con `?show=REC.CH,...&t0=&t1=`. Comtrader recibe
nombres de canales, nunca un circuito; sin circuito, todo sigue igual que hoy.

```
PC del ingeniero                                     PC de tiempo real
  hil console (la ventana de OpenHIL)
     └─ la página en vivo de Comtrader, dentro ◄─┐
  comtrader capture ──► proyecto (registros)   ◄─┼─ TCP ─ hil serve ─┬─ lee ───► anillo ◄─ lazo
  hil set, un agente ────────────────────────────┘                   └─ escribe ► buzón ──► lazo
```

- **[decidido 2026-12-19] Una sola ventana, dos programas.** Para mover una consigna y ver qué
  pasa, la ventana es la de OpenHIL (su DESIGN §3d), con esta página en vivo incrustada. Comtrader
  no sabe que está dentro de otra ni gana botones de mando; para un registro se abre solo.
- **Dónde corre.** En la PC de quien mira, con sus registros en su disco. La corrida de otra
  máquina llega por el protocolo de OpenHIL (su DESIGN §3e), no por SSH: `comtrader view --live
  lab/tworate` y `comtrader capture --live lab/tworate` leerían de la red lo que hoy leen del
  anillo, pidiendo solo los canales que usan. Hoy `--live` es solo la misma PC. El servidor de
  Comtrader sigue escuchando únicamente en `127.0.0.1`.
- **Lo que suma a la página en vivo:**
  - **Capturas**: con `view --live` en un proyecto, la página lista las capturas que
    `comtrader capture` va escribiendo en él (la página sigue al proyecto, §14.1): hora de la
    corrida, qué cambió (`m 0,8→0,9`, `conv.GHA 0→1`), una línea de `analyze` y las notas. Un clic
    congela la vista y abre la captura como registro; el eje es el tiempo de la corrida, así que
    queda sobre el tramo que la página tiene. La página sigue sin escribir en el proyecto: quien
    escribe es `capture` (la persona, otro proceso o el agente).
  - **Estado de la corrida**: de la cabecera del anillo: corriendo o terminada, tiempo, pasos o
    ventanas, la peor contra el plazo, atrasos (campos que OpenHIL agregaría en el lugar libre de
    su cabecera, su DESIGN §3c, "Falta"). Es un dato del anillo, no del circuito.
- **Lo que no es de Comtrader:** dibujar el circuito (CTP) y dar consignas (OpenHIL). Una
  consigna aparece aquí solo como lo que es para un registro: un canal más (las entradas son
  canales del anillo, con su nombre y su unidad) y el disparo de una captura.

**`comtrader capture`** **[hecho 2026-12-16]**, el mismo para la persona, la página y el agente
(`Comtrader/app/CommandsCapture.cpp`, solo en el nativo):

```
comtrader capture --live NAME --on CH [--above LEVEL] [--pre S] [--post S] [--hold S] [--freq F]
                  [--v VA,VB,VC --i IA,IB,IC]... [--k0 M,D | --z1 M,D --z0 M,D] [--trip NAME]
                  [--as BASE] [--follow [--count N]] [--timeout S] [--json]
```

Mira `CH` en el anillo. El disparo es la trama en que `CH` toma otro valor (un interruptor, una
compuerta, una consigna: cada entrada es también un canal del anillo) o, con
`--above`, la trama en que `|CH|` pasa de `LEVEL` (una corriente que sube: el disparo de un
registrador). Toma `--pre` del anillo (por defecto 0,1 s) y espera `--post` (0,3 s; menos si la
corrida termina antes), y lo escribe en el proyecto como un store, `BASE@T` (`T` el tiempo del
disparo en la corrida, con `_` por el punto: `pwm@0_004810`; `BASE`, el nombre del anillo), con
su línea en `history` (la captura se puede repetir con lo que dice). El `meta.json` es el que la
página escribe al congelar, más `capture` (canal, de, a, trama, t, pre, post, hold) y la marca
de tiempo del disparo; el eje es el tiempo de la corrida, el mismo de `ctp run`, así que no
hace falta alinear para comparar. Después corre `analyze --save` sobre la captura y lo da con ella: con
los voltajes y corrientes que encuentra por sus nombres o, si los nombres no lo dicen (un caso de
ATP: `grid.W1.i`), con los de `--v` y `--i`, que se repiten para analizar más de un lugar (los dos
extremos de una línea; con `--json`, el primero en `analyze` y los demás en `analyze_more`).

Con `--json` responde `{record, live, trigger: {channel, above?, from, to, t, frame}, start, end,
samples, channels, analyze}`; con `--follow`, una línea por captura, sin terminar (o `--count N`
capturas), que es como un agente sigue una corrida: la corre de fondo y recibe un aviso por cada
una. `--hold` (por defecto `--post`) es el tiempo muerto tras un disparo. Nada se arma solo:
`--on` nombra el canal, porque las compuertas de un convertidor cambian miles de veces por
segundo. Si la corrida aún no empezó, o el anillo es de una que ya terminó, espera la siguiente;
termina sin captura si la corrida que vio terminar no disparó, o con `--timeout S` sin disparo.
`--freq`: la frecuencia del sistema, si se quiere declarar en la captura; sin ella,
`analyze` la mide. Sobre la captura sirven todos los comandos: `analyze`, `phasor`, `sequence`, `stats`,
`compare` contra `ctp run` del mismo cambio, `plot`, `note`; para un escalón, `comtrader step`
(subida, sobrepaso, asentamiento; aún no existe).

Probado con el escritor de anillos de prueba (`tests/capture.sh`: nivel y cambio, `--follow`
con tiempo muerto, lo que rechaza) y con OpenHIL: el grupo PWM (`conv` a 1 µs, `grid` a 125 µs),
`--on conv.GHA --follow --count 3 --hold 0.02`, tres capturas en las conmutaciones de la
compuerta, y sus 17 157 valores iguales, bit a bit, a los de `ctp multi` fuera de línea.

- **El agente** es un cliente más, fuera del lazo, en la PC del ingeniero. Usa los mismos comandos
  con `--json`, y lo que escribe en el proyecto aparece en la página mientras trabaja. Una orden
  la da por OpenHIL (`hil set`), solo si la corrida arrancó con `--control`; lo que necesita un
  instante exacto, con `--at`. Los registros privados no salen hacia el proveedor del modelo sin
  permiso explícito.
- **Orden:** (1) `capture` (hecho); (2) las entradas del `sim` en CTP y el buzón de OpenHIL (hecho
  2026-12-19); (3) el servidor y el protocolo de OpenHIL; (4) `--live` por la red aquí; (5) la
  ventana de OpenHIL con esta página dentro, y las capturas en la página.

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
- **C — Auto.** `comtrader report [REC|FILE.cfg] -o report.pdf` **[hecho 2026-12-21]**: una
  página carta con lo que concluye `analyze` arriba (la falla, su inicio, el disparo, el despeje
  en ms y ciclos, la mayor corriente, la menor tensión, la impedancia del lazo, la frecuencia),
  y debajo tensiones, corrientes (en kA si llegan a 2 kA) y los binarios (`--digitals`: los
  nombrados, o los que importan: un disparo, un interruptor, un arranque). Tiempos desde el
  trigger, como el eje. La ventana: 3 ciclos antes del inicio a 3 después del último cambio.
  Escribe su spec junto a la página (`out/report.json`) para editarlo y volver a dibujarlo con
  `plot --spec`; no guarda nada en el proyecto (no deja hallazgo). Se probó con una tabla de
  fasores antes/falla/después y un diagrama fasorial al lado: se quitaron, la página perdía la
  elegancia. La tabla SOE y el pie quedan sin hacer.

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
  herramientas antiguas: `--rev 1999` o `--rev 1991`, con `--dat int16` (el default fuera de
  2013) o `ascii`. FLOAT32 es de 2013: con otra revisión se rechaza, igual que una revisión que
  la norma no tiene (2026-12-19). 1991 se escribe en su formato: sin año en la primera línea,
  sin razón ni P/S en los analógicos, sin fase ni `ccbm` en los digitales, fechas `mm/dd/yy` y
  sin multiplicador de tiempo.
- **Cuantización en 16 bits:** un canal crudo conserva su `a,b` (round-trip exacto) solo si sus
  valores son múltiplos enteros de `a` que caben en 16 bits; si no (un canal leído de FLOAT32,
  con `a = 1`), se cuantiza sobre su rango, como una derivada.
- **Faltantes (NaN)** se escriben como la revisión los marca: `99999` en ASCII de 1991 y 1999,
  campo vacío en ASCII de 2013, `0x8000` en BINARY, `0x80000000` en BINARY32; en FLOAT32, NaN.
  Un `.dat` ASCII de 1999 termina con `0x1A` (6.3).
- **Los cuatro tipos de `.dat`** (2026-12-21): `--dat float32|int32|int16|ascii`; FLOAT32 y
  BINARY32 solo en 2013. Un `.cff` lleva cualquiera de los cuatro (`DAT ASCII` sin cuenta de
  bytes).
- **Campos de texto:** sin comas (el separador; se cambian por `_`) ni fines de línea, y en 1999
  y 2013 no más largos que su campo (64 en estación, equipo, canal y `ccbm`; 2 en fase; 32 en
  unidad). En 1999 además (2026-12-29): solo ASCII (un carácter de fuera es `?`), una unidad
  vacía se escribe `-` (es crítica, 5.3.3), las fechas con seis decimales (5.3.7), y se avisa si
  el nombre del archivo no es de DOS (8 caracteres, cl. 3). En toda revisión P/S es `P` o `S` y
  el estado normal 0 o 1. Un registro sin canales o sin muestras no se escribe (`TT` y `endsamp`
  valen 1 al menos), ni una estampa `0xFFFFFFFF`, que marca la faltante. Cada cambio se avisa.
- **Registros largos:** una estampa cuenta microsegundos por `timemult` en 32 bits; pasados 71
  minutos se escribe el menor multiplicador potencia de diez que alcanza. 1991 no tiene
  multiplicador: un registro así se rechaza con `--rev 1991`.
- **Nombres de un store en COMTRADE:** el canal conserva su nombre del store, así que
  se llama igual en el store, en el COMTRADE y en Comtrader (`M.a.v` → `r.M.a.v`). Los campos
  propios de COMTRADE llevan lo demás: `ch_id` = el nombre (`M.a.v`), `ph` = la fase (`A`),
  `ccbm` = la barra o el elemento (`M`), `uu` = la unidad (`V`), y `station_name` = el caso.
- **Frecuencia:** la del registro (`line_frequency`), `--freq 50|60`, o la que muestran
  todas sus tensiones; nunca un valor por defecto (el `.cfg` la declara y todo lector la toma como la
  fundamental, y hay lugar para una sola: con dos sistemas se pide `--freq`).
- El lector acepta los cuatro tipos de `.dat` (ASCII, BINARY, BINARY32, FLOAT32) con fin de
  línea CR LF o LF: todo lo que el writer emite se relee igual.
- Combinar señales de distinta tasa en un COMTRADE requiere grilla común (`resample`); derivadas
  intra-registro (misma tasa) no.
- **Muestra a muestra** (2026-12-21): `io::ComtradeStream`, para un registrador. Los canales se
  dicen una vez, cada muestra va al `.dat` al llegar y `close()` escribe el `.cfg` con la cuenta
  final; la memoria es de una muestra. Un `.dat` entero (int16, int32, ASCII) necesita la escala
  antes de la primera muestra: `a` y `b` (el paso y el offset del conversor), o el rango del
  canal (`min`, `max`), del que salen como en el writer de registro completo. Un valor fuera del
  rango se escribe en su extremo y `close()` dice cuántos fueron. El disparo se da como número de
  muestra, incluso una ya escrita (el pre-disparo de un anillo), y su hora sale de la primera
  muestra más n/fs. El multiplicador de tiempo se fija al inicio desde `longest`, la duración
  máxima declarada; una estampa que no cabe se rechaza. Comparte con `writeComtrade` la escritura
  del `.cfg` (`io/CfgText.hpp`): con el mismo rango, los dos dan los mismos bytes en las ocho
  combinaciones de revisión y tipo (`tests/comtrade_stream.cpp`). Un escritor para un
  microcontrolador (sin heap, sin archivos) queda fuera: el enfoque es un equipo con CPU, y lo
  demás lo hace el fabricante.
- **[abierto]** ¿Con qué herramientas deben ser compatibles los COMTRADE generados? Define el
  default de `--rev`/`--dat`.

---

- **Mismos bytes en todo sistema.** El `.cfg` y el `.dat` ASCII terminan cada línea en CR LF
  (C37.111), escritos en modo binario: Linux y Windows dan el mismo archivo. Un PDF de `plot`
  lleva su fecha de creación; con `SOURCE_DATE_EPOCH` (convención de builds reproducibles)
  la fecha queda fija y la misma figura da el mismo archivo (los `run.sh` de los ejemplos la fijan).

### 16.1 El validador: `comtrader check` (2026-12-30)

El lector es tolerante: lee lo que puede y avisa poco. `check` es lo contrario: lee el `.cfg`
otra vez, a la letra y por su cuenta (`io/ComtradeCheck`, en `libcomtrade`, sin el lector de
por medio), y luego el `.dat` contra lo que el `.cfg` declara. No necesita proyecto y no escribe
nada.

- **El `.cfg`, por revisión (1991, 1999, 2013).** Cantidad de campos de cada línea (10 o 13 un
  analógico, 3 o 5 un digital), `TT = ##A + ##D`, canales numerados desde 1 y en orden, unidad
  no vacía (desde 1999), `a`, `b`, `skew`, mínimo y máximo numéricos y en orden, relación
  primario/secundario, `P` o `S`, estado normal 0 o 1, frecuencia, `nrates` y sus líneas
  `samp,endsamp` crecientes, las dos fechas (formato, que sean una fecha y una hora, seis
  decimales; el disparo dentro del registro), tipo del `.dat` (los de 2013 solo en 2013),
  `timemult`, y en 2013 las dos líneas de código de tiempo. Líneas de más, y líneas terminadas
  solo en LF.
- **El `.dat` contra el `.cfg`.** Tamaño binario múltiplo del tamaño de una muestra; cantidad de
  muestras igual a la declarada; números de muestra desde 1 y consecutivos; estampas que no
  retroceden; estampas contra la tasa declarada (media muestra de diferencia ya es la hora de
  otra muestra: error si las estampas corren a otra tasa, aviso si es deriva); con `nrates 0`,
  toda muestra con su estampa; en ASCII, campos por línea, valores numéricos, digitales 0 o 1;
  valores dentro del mínimo y máximo del canal; bits sobrantes de la última palabra de
  digitales en 0. Los valores marcados como faltantes se cuentan (nota).
- **Tres gravedades.** `error`: la norma no se cumple. `warning`: se lee como se quiso, pero no
  está escrito como la norma lo escribe. `note`: permitido, y conviene saberlo (un nombre
  repetido, valores faltantes, sin año de revisión). Cada hallazgo lleva su archivo, su línea
  (del `.cfg` o de un `.dat` ASCII) o su muestra, y la cláusula de C37.111-1999 (la misma
  numeración que IEC 60255-24:2001), por número: el texto de la norma no se copia.
- **Salida.** Texto, o `--json` (`conforms`, `revision`, `format`, `samples.declared`,
  `samples.found`, `errors`, `warnings`, `notes`, `findings[]`). Código de salida 0 si todo
  conforma, 1 si algún registro no, 2 si alguno no se pudo leer. Varios archivos, cada uno.
- **Qué no es.** Valida el archivo, no las señales: una fase invertida, una relación de TC mal
  puesta, una tasa declarada que no es la real cuando las estampas la repiten, son de `analyze`.
- **El arreglo.** No hay orden que corrija el archivo dado, que nunca se toca. Lo que `open`
  lee igual, `export --comtrade` lo escribe conforme (lo prueba `tests/comtrade_check.sh`:
  un registro con faltas, leído y vuelto a escribir, pasa `check`). Una orden que lo haga en un
  paso y diga qué cambió queda por conversar (§19): no toda falta tiene un arreglo único
  (si el `.dat` trae menos muestras que las declaradas, ¿cuál de los dos manda?).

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

- **[por conversar 2026-12-30] Arreglar un COMTRADE que no conforma.** `check` dice qué falta
  (§16.1) y `open` + `export --comtrade` ya escriben una copia conforme. Falta decidir si hay
  una orden de un paso (¿`check --write PREFIJO`?, ¿`export` desde el archivo sin proyecto?)
  que escriba la copia, la valide y liste qué cambió y qué no pudo decidir sola. El archivo
  dado no se modifica.
- **[hecho 2026-12-21] Versión y autoría.** `comtrader version` dice el número, el commit con que
  se compiló, el autor con su correo como contacto (Renzo Fabian <renzo.fe@ieee.org>), la
  licencia, sin garantía, y el repositorio; `help` termina con una línea de autor. Texto solo ASCII (una consola de Windows sin
  UTF-8). Versionado semántico, en 0.x mientras la interfaz pueda cambiar: los comandos, sus
  flags, el `--json` (del que dependen los agentes) y el formato de `.comtrader/`; en 0.x la
  cifra menor sube con un cambio incompatible de eso, el parche con las correcciones. El número
  está solo en `CMakeLists.txt` (`project(... VERSION)`, más `-dev` entre versiones); una
  versión: quitar `-dev`, etiquetar `vX.Y.Z` en master, volver a ponerlo. El commit lo escribe
  `cmake/Version.cmake` en cada compilación: de git (con `-dirty` si hay cambios sin commit), o
  de `.git_archival.txt`, que GitHub completa al armar un archivo del repositorio
  (`export-subst`), como el que descargan `install.sh` e `install.ps1`. El motor de la página
  dice solo el número: la página va en el repositorio y un commit dentro cambiaría con cada
  commit. **[pendiente]** licencia Apache 2.0 cuando salga el demostrador.
- **[hecho 2026-12-21] Ayuda y manual.** `comtrader help CMD`, `CMD --help` y `CMD -h` dan el
  uso y la descripción de un comando, del mismo catálogo que `help` (en un proyecto o no; antes
  `help CMD` ignoraba CMD y `CMD --help` fallaba). `man comtrader`: `doc/comtrader.1.in`, roff
  escrito a mano (qué es, canales, comandos agrupados, salida, códigos de salida, archivos,
  entorno, ejemplos, autor); CMake le escribe la versión y la fecha y `cmake --install` lo deja
  en `share/man/man1` (no en Windows, que no tiene `man`). `tests/manual.sh` exige que el
  manual y el catálogo nombren los mismos comandos, que `groff -ww` lo lea sin avisos y que se
  instale. Las opciones de cada comando están solo en el catálogo (`help CMD`), no en el manual.

- **[hecho 2026-12-21] El texto de las medidas, para leerlo.** `phasor`, `sequence` y `stats`
  dan cinco cifras significativas y los ángulos con dos decimales (antes `436.642 A @ -99.9701
  deg`, `abs_max=13421.5693359375`); el valor completo está en `--json`. `sequence` dice qué
  tres fases y en qué instante, para leer varias seguidas. `select` dice cuántos canales y no
  las rutas absolutas del store (están en `--json`). El aviso de `phasor --series` dice qué
  significa: `_freq` no es confiable donde la magnitud baja de 1/5 de su mediana. Las salidas
  copiadas en los README de los ejemplos y sus figuras se regeneraron con el programa actual.
  En las figuras, el nombre de cada binario va a la izquierda del recuadro, sobre la línea de su
  fila (dentro, una barra que empezaba temprano lo tapaba). La página del `.CEV` muestra tensiones
  y corrientes como magnitud RMS de todo el evento, no 36 ciclos de senoide.

- **[hecho 2026-12-21] `report`: una falla en una página** (§15, camino C). `plot` dibuja la
  cabecera dentro del margen de la página (`page.margin`); antes la ponía en el borde. Si el
  registro no da relaciones (un `.pl4`), `analyze` no nombra el lado del lazo y `report` dice
  "as recorded"; antes decía "primary" aunque fueran ohmios secundarios. En los resúmenes de
  `plot`, el ángulo de un fasor va tras la unidad, "115.33 kV @ 39.1°": la fuente no tiene "∠".
  Si el registro da las tensiones en V, `report` las dibuja en kV cuando su pico antes de la
  falla llega a 2000 V, como las corrientes. La cabecera de `plot` va en una línea solo si la
  fuente y la hora caben cada una en su mitad junto al título centrado; antes un nombre largo
  se montaba sobre el título.

- **[hecho 2026-12-21] Instalar compilando en la máquina del usuario.** El demostrador
  (GitHub Pages, la terminal en el centro) invita a descargar; lo que se descarga es el código,
  y un script lo compila e instala: `install.sh` (Linux, macOS; g++ o clang) e `install.ps1`
  (Windows, g++ de MinGW-w64). Si en Windows falta g++ o CMake, o no sirven, `install.ps1`
  ofrece descargar WinLibs (g++ 16.2 con CMake 4.4 y Ninja en un zip de 274 MB), sin instalar
  nada ni pedir administrador: la URL y el SHA-256 del zip están escritos en el script, que lo
  verifica, lo descomprime donde compila y lo borra al terminar. Desde 2026-12-29 ya no usa
  `winget`, que puede pedir permisos: así lo puede hacer el agente de un visitante en una
  máquina de empresa. `-Portable` lo usa aunque haya otro g++; `COMTRADER_YES=1` responde que
  sí sin preguntar (con `irm ... | iex` no se pasan opciones). El CI lo prueba en un trabajo
  aparte (`windows-portable`). Un binario compilado en la máquina no lleva la marca de "descargado", así que ni
  Gatekeeper ni SmartScreen lo detienen, sin firmas. Van a `~/.local/bin` o
  `%LOCALAPPDATA%\Programs\comtrader\bin` (`cmake --install`). En MinGW el `.exe` se enlaza
  estático: solo depende de DLL del sistema. El CI (`.github/workflows/ci.yml`) corre esos
  mismos scripts con `--test` en Linux, macOS y Windows, y arma la página con Emscripten
  7.0.5. **[pendiente]** binarios firmados en Releases (Apple Developer ID; en Windows
  Artifact Signing o un certificado), para quien no quiera compilar.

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
- **[hecho 2026-12-15]** El visor (`comtrader view`, §14.1) y el motor en WebAssembly
  (§14.2). Sustituye a la ventana Cairo `view --watch` prevista: la página sigue al proyecto.
- **[abierto]** ¿`web/dist/comtrader.html` (generado, 1,4 MB) va en git, como las fuentes, o
  se ignora y `view` exige Emscripten para compilar?
- **[hecho 2026-12-15, borrador]** Modo en vivo del visor sobre el anillo de OpenHIL (§14.3).
- **[hecho 2026-12-15]** Un `meta.json` sin bloque `source` es un store nativo (una corrida de
  CTP, un tramo congelado): `select`, `analyze` y los digitales lo tratan como tal. Antes
  `select` sobre un store de CTP fallaba buscando un `.cfg` que no existe.
- **[pendiente]** Del visor: disparo y captura desde la terminal (§14.3);
  copiar al navegador solo los canales que se piden; el camino binario del `.dat` al store.
- **[fase futura]** `resample` para aritmética inter-registro de distinta tasa.
- **[fase futura]** `ctplot` standalone sobre la biblioteca de plot.
- **[fase futura]** Armónicos/THD y características de zona como medidas built-in (§9 Tier 3).
- **[fase futura]** `Pl4Writer`, otros formatos de export.

## 20. Propuesta: Sampled Values y GOOSE (2026-12-29, por conversar)

Era la propuesta para conversarla antes de programar. Las etapas 1 y 2 (leer una captura) están
hechas; 20.8 dice cómo quedaron y en qué se apartan de lo propuesto. Lo demás sigue por conversar;
20.9 es la propuesta de la etapa 5, ver el bus en vivo.

### 20.1 Qué

Comtrader como visor del bus de proceso: abrir una captura de red (`.pcap`, `.pcapng`) con los
Sampled Values de IEC 61850-9-2 y los GOOSE de IEC 61850-8-1, y tratarla como cualquier otro
registro. Se analiza, se mide, se compara con una simulación, se dibuja y se exporta como
COMTRADE. Comtrader sigue leyendo y no envía nada a la red, ni SV ni GOOSE. Lo que publica
muestras es OpenHIL, no Comtrader.

Sirve para:
- ensayar un relé de bus de proceso: ver las muestras que recibió y el GOOSE con que disparó;
- revisar lo que publica una merging unit o el propio OpenHIL: tasa, tramas perdidas,
  sincronización, calidad;
- comparar un ensayo con la corrida de CTP que lo generó (`compare`).

### 20.2 Lectura: un lector más, al store

`PcapReader`, como los de `.pl4`, PSCAD o MAT: lee la captura y escribe el store (§4, §5). No
pasa por COMTRADE. Todo lo que ya trabaja sobre el store sirve sin cambios: `analyze`,
`phasor`, `locate`, `soe`, `compare`, `report`, la página y `export --comtrade`.

- **Formatos.** `.pcap` (cabecera de 24 bytes, luego registros con su hora) y `.pcapng`
  (bloques). Los dos se escriben en C++ sin bibliotecas. Las tramas Ethernet pueden venir con
  o sin etiqueta VLAN 802.1Q.
- **Qué se toma.** EtherType `88-BA` son Sampled Values y `88-B8` son GOOSE (8-1, tabla C.2). El
  resto de la captura se ignora, y `open` dice cuántas tramas había de cada clase.
- **Decodificación.** BER, tal como lo definen 9-2 (`savPdu`: `noASDU`, y por ASDU `svID`,
  `smpCnt`, `confRev`, `smpSynch`, `smpRate` y las muestras) y 8-1 (`gocbRef`,
  `timeAllowedtoLive`, `datSet`, `goID`, `t`, `stNum`, `sqNum`, `simulation`, `confRev`,
  `allData`).

### 20.3 Sampled Values: un registro por flujo

- **Un registro por `svID`** (más el APPID y la MAC de origen, si dos flujos repiten el
  `svID`), como hoy un registro por tramo de tasa. Cada merging unit tiene su tasa, y cada
  lugar tiene su frecuencia.
- **Los canales.** Sin SCL se usa el conjunto `PhsMeas1` de IEC 61869-9 (6.903.10): IA, IB,
  IC, IN y VA, VB, VC, VN, en ese orden, cada uno con su calidad. La corriente es un entero en
  mA (factor 0,001); la tensión usa la escala de su TVTR. Si un flujo no tiene ocho valores, se
  nombran `S1`, `S2`... y se avisa. Con el archivo SCL (IEC 61850-6) los nombres y escalas salen
  del conjunto de datos declarado; ver 20.6.
- **El tiempo.** `smpCnt` cuenta las muestras dentro del segundo y vuelve a 0. La muestra n
  está en `n / smpRate` desde el primer segundo completo. Si falta una trama, falta su
  `smpCnt`: queda un hueco de NaN y el tiempo sigue uniforme (`time.type = "uniform"`), sin
  `time.f64`. La hora de llegada de cada trama a la captura no da el tiempo de la muestra: se
  guarda aparte para medir la latencia.
- **La hora absoluta.** Con `smpSynch` global (2), el segundo que cuenta `smpCnt` es el de PTP,
  pero la trama no trae la hora del día; se toma la de la captura, redondeada al segundo de la
  primera muestra con `smpCnt = 0`. Con `smpSynch` 0, solo la hora de la captura, y se avisa que
  el registro no está sincronizado.
- **Calidad.** Una muestra con calidad `invalid` se guarda como NaN, igual que un faltante de
  COMTRADE, y `select` dice cuántas hay. Los demás bits (`test`, `questionable`, la fuente) se
  resumen en `meta.json`. Si cambian durante la captura, van como binarios
  (`VA.q.test`...).
- **`meta.json`**, en un bloque `sv` del registro: `svID`, APPID, MAC de origen, `confRev`,
  `smpRate`, la variante de 61869-9 (`F4800S2I4U4`), las tramas perdidas, repetidas y fuera de
  orden, y los cambios de `smpSynch`.

### 20.4 GOOSE: binarios con la hora del mensaje

- **Un registro por `gocbRef`**, con un binario por miembro del conjunto de datos (`allData`).
  Sin SCL, `GO1.1`, `GO1.2`...; con SCL, el nombre del miembro.
- **Las transiciones.** Un cambio de estado sube `stNum` y trae en `t` la hora en que el
  publicador vio el cambio. Esa es la hora de la transición en `digital.json`, no la de
  llegada. Las retransmisiones (mismo `stNum`, `sqNum` mayor) no son transiciones. Sirven para
  saber si el suscriptor tenía el mensaje vigente.
- **Tiempo de vida.** Si pasan más de `timeAllowedtoLive` sin mensaje (8-1 da 2·TAL más un
  margen), el suscriptor declara perdida la asociación. Ver 20.5 para cómo marcarlo.
- **Latencia.** La diferencia entre la llegada a la captura y `t` es la latencia del GOOSE,
  algo que interesa en un ensayo. Se guarda, y `soe` puede mostrarla.
- **`simulation` y `test`.** Un mensaje simulado se marca en `meta.json` y en `soe`: un
  disparo de ensayo no debe leerse como uno real.

### 20.5 El formato: lo que hay y lo que habría que agregar

**Hoy.** Los binarios van en `digital.json`, como estado inicial y tiempos de cambio:
`{"TRIP": {"initial": 0, "transitions": [[0.100, 1], [0.200, 0]]}}`. Cada par es el tiempo
local del registro, en segundos (número JSON de doble precisión), y el estado, 0 o 1. No hay
grilla: un binario no se muestrea a la tasa de los analógicos, como en COMTRADE, sino que cada
cambio queda en su instante. Para GOOSE eso ya es lo correcto: la hora `t` del mensaje queda
tal cual, sin redondear a una muestra.

**La idea: dos familias de canales, no dos tipos de dato.** Lo que distingue a un canal no es si
guarda un bit o un real, sino cómo llega el valor en el tiempo:

- **Muestreado**: un valor en cada instante de una grilla (`time` del registro). Tensiones,
  corrientes, la salida de un integrador. Va en `<CH>.f32` / `<CH>.f64`, como hoy.
- **Por cambio**: un valor que vale desde su instante hasta el cambio siguiente (retención de
  orden cero). Un disparo, la posición de un interruptor, un tap, un ajuste, una consigna, una
  medida que llega por GOOSE. Va en `digital.json`, que hoy guarda solo 0 y 1.

Un canal por cambio puede ser de cualquier clase. La clase la declara `meta.json`:

| `kind` | valores | ejemplos |
|---|---|---|
| `binary` (lo de hoy, y lo que vale sin `kind`) | 0, 1 | TRIP, 52A, PICKUP |
| `dbpos` | 0 intermedio, 1 abierto, 2 cerrado, 3 malo (8-1, `Dbpos`) | XCBR.Pos por GOOSE |
| `enum` | enteros, con el nombre de cada uno en `states` | modo de un control, estado del recierre |
| `int` | enteros | tap, contadores, `stNum` |
| `real` | reales, con su `unit` | una consigna de OpenHIL, un ajuste de CTP, una medida por GOOSE |

```json
"digital": {
  "file": "digital.json",
  "channels": {
    "TRIP":   { },
    "XCBR1":  { "kind": "dbpos" },
    "79.ST":  { "kind": "enum", "states": {"0": "ready", "1": "dead time", "2": "lockout"} },
    "TAP":    { "kind": "int" },
    "SET.P":  { "kind": "real", "unit": "pu" }
  }
}
```

```json
{
  "TRIP":  { "initial": 0,    "transitions": [[0.1253, 1], [0.1800, 0]] },
  "SET.P": { "initial": 0.80, "transitions": [[0.350, 1.05]] },
  "XCBR1": { "initial": 2,    "transitions": [[0.1420, 0], [0.1610, 1], [0.900, null]],
             "arrival": [0.1427, 0.1617, null], "quality": ["good", "good", "invalid"] }
}
```

**Lo que dice cada par.** `[t, v]`: desde `t` (tiempo local del registro, segundos), el canal
vale `v`, hasta el par siguiente. `initial` vale desde el comienzo del registro. Es un intervalo
cerrado a la izquierda: en `t` exacto ya vale el nuevo. Los pares van en orden de `t`; dos pares
con el mismo `t` son dos cambios en el mismo instante, y vale el último.

**Lo que se agrega al formato**, todo aditivo:

1. **`kind` en `meta.json`** (tabla de arriba), con `states` para `enum` y `unit` para `real`.
   Sin `kind`, binario: un `digital.json` de hoy se lee igual.
2. **`null` como valor: desconocido.** Vence el tiempo de vida de un GOOSE, la calidad es
   inválida, se perdió la comunicación. Hoy no hay cómo decirlo, y repetir el último estado
   sería mentir. Se dibuja como un tramo sombreado y `soe` lo dice.
3. **Arreglos paralelos opcionales**, del mismo largo que `transitions`: `arrival` (la hora de
   llegada, para la latencia de un GOOSE) y `quality` (`good`, `invalid`, `questionable`,
   `test`). Paralelos y no un tercer elemento en el par: puede haber más de uno, y quien no
   los conoce los ignora sin leer mal los pares. Mejor que lo que propuse antes (un tercer
   elemento).
4. **La versión.** `meta.json` dice `"version": 1`. Un lector de hoy convierte cada estado a
   entero (`soe`, `plot`, `table`, `export`, la página): un real 1.05 se leería como 1 sin aviso.
   Por eso un registro con algún canal que no sea `binary` se escribe con `"version": 2`, y
   todo lector rechaza una versión que no conoce, en vez de leerla mal. Un registro solo con
   binarios sigue en 1. **[por hacer]** que los lectores de hoy comprueben la versión (hoy no
   la miran).

**Cómo se usa cada clase.**
- **Dibujo:** `binary` y `enum` como barras con el nombre del estado; `dbpos` con sus dos
  estados estables y el intermedio y el malo marcados; `int` y `real` como escalera, en el área
  de los analógicos y con su unidad; `null` sombreado.
- **`soe`:** cada cambio con su valor (`TAP 5 → 6`, `SET.P 0.80 → 1.05 pu`, `XCBR1 closed → intermediate`).
- **Medidas:** las de onda (fasores, `analyze`, `locate`) son de los muestreados. Una escalera
  se lleva a la grilla solo si se pide, con el `resample` de §19.
- **COMTRADE (`export`):** `binary`, un canal de estado; `dbpos`, dos (`.open`, `.closed`);
  `enum`, `int` y `real`, un canal analógico con el valor retenido en cada muestra. Se pierde la
  hora exacta del cambio (queda en la muestra siguiente) y se avisa.

**Dónde va cada cosa.**
- Lo que cambia casi en cada paso es muestreado, aunque sea un entero (por ejemplo `smpCnt`).
  La regla: por cambio si el valor se mantiene durante varias muestras.
- Un entero muestreado va en `.f64` (exacto hasta 2^53); en `.f32` solo hasta 2^24.
- En `digital.json` los números son JSON de doble precisión: un tiempo de un mes de corrida
  conserva el nanosegundo, y un entero es exacto hasta 2^53.

**El PWM: un binario por cambio, que se dibuja como PWM.** Como dato, una compuerta es un
binario: 0 o 1, con los instantes exactos en que conmuta. Guardarlo por cambio es lo más fiel:
el instante no queda redondeado a una grilla (hoy, en el anillo, se recupera con `--parts` de
OpenHIL) y ocupa mucho menos. Una portadora de 5 kHz son unas 10 000 conmutaciones por segundo y
por compuerta: 80 kB/s como tiempos en `float64`, contra 4 MB/s muestreada en `.f32` a 1 MHz, y
sin perder el instante. La regla de §14.1 no cambia: el PWM no se dibuja como un binario de
relé, en barras, sino por pierna (`measure/Pwm`).
- **Qué se agrega:** el rol, en `meta.json`, para que nadie tenga que adivinar las piernas por el
  nombre (lo que §14.1 deja abierto): `"kind": "binary", "pwm": {"converter": "VSC1", "leg":
  "A", "side": "up"}`. Con eso, `plot`, `look`, `events` y la página dibujan la pierna sin
  deducirla.
- **La compuerta y la conducción son dos binarios distintos.** La orden de compuerta (`up`/`dn`)
  y la conducción de la válvula (`K.closed` de CTP, con el diodo) se guardan como canales
  separados. Solo en la orden se ve el tiempo muerto.
- **Bloqueado** es 0 en las dos compuertas, no `null`: se sabe que están abiertas.
- **El volumen** es el caso del `<CH>.ev` de abajo: miles de cambios por segundo en JSON es
  demasiado. Para un binario basta guardar los tiempos, porque el valor alterna: 8 bytes por
  cambio, con `initial` en `meta.json`.

**Quién lo escribe y quién lo lee.**
- **CTP:** el estado de interruptores y válvulas y las órdenes de compuerta (`binary`, con su
  rol `pwm`), los modos de un control (`enum`) y
  los parámetros y consignas que cambian durante la corrida (`real`).
- **OpenHIL:** las consignas de `hil set` (`real`), el estado de la corrida (`enum`). **[por
  acordar]** cómo van los canales por cambio en el anillo en vivo (§14.3), que hoy lleva solo
  muestreados.
- **Comtrader:** los lectores (`.pcap` con GOOSE, `.cev`, COMTRADE), las derivadas (`intervals
  --as`) y todo lo que dibuja o mide.

**Abierto.**
- **El nombre.** `digital.json` ya no describe lo que guarda. Lo escribe CTP: renombrarlo cuesta
  compatibilidad. Por ahora se queda; si se cambia, un lector acepta los dos nombres.
- **Texto como valor** (un mensaje de evento de un relé, una cadena visible de GOOSE): no está
  en la tabla. Si hace falta, `kind: "text"`, con cadenas como valores.
- **Volumen.** JSON alcanza para miles de cambios por canal. Más que eso (un PWM, una corrida
  larga de OpenHIL), un archivo binario por canal, `<CH>.ev`, sin cabecera y little-endian, tan
  simple de leer como un `.f32`: pares `float64` (tiempo, valor), con NaN como desconocido; para
  un `binary`, solo los tiempos, porque el valor alterna desde `initial`. `meta.json` dice cuál
  de las dos formas usa cada canal.
- **En el artículo:** la distinción muestreado / por cambio, y que un mismo store la lleva desde
  la simulación (CTP), el tiempo real (OpenHIL) y el campo (COMTRADE, SV y GOOSE).

En los analógicos no hace falta tocar nada: `.f32`, NaN para lo inválido y la escala ya aplicada
(sin el `a·x + b` en 16 bits de COMTRADE) sirven tal cual.

### 20.6 SCL (IEC 61850-6), después

El archivo `.scd`/`.cid` (XML) dice los nombres de los flujos y de sus conjuntos de datos, y las
escalas. Sin SCL, la propuesta ya funciona con `PhsMeas1` y nombres genéricos. Leer XML exige
escribir un analizador propio (sin bibliotecas), así que va en una segunda etapa:
`open captura.pcap --scl subestacion.scd`.

### 20.7 Etapas

1. `.pcap`/`.pcapng` con SV de `PhsMeas1`: un registro por flujo, tramas perdidas como NaN,
   `meta.json` con lo de 20.3. Pruebas con capturas que escribe la propia prueba (los bytes de la
   trama según 9-2), sin capturas reales en el repositorio.
2. GOOSE booleanos en `digital.json`, con la hora `t`, y SV y GOOSE de una misma captura
   alineados en un proyecto (`soe` con la falla y el disparo).
3. Los canales por cambio de 20.5 (clases, `null`, `arrival`, `quality`, versión 2),
   acordados con CTP y OpenHIL, y los lectores que comprueban la versión.
4. SCL.
5. En vivo, leyendo la red (necesita permisos de captura: `CAP_NET_RAW` en Linux), por el mismo
   camino que `view --live` (§14.3). Propuesta en 20.9.

### 20.8 Lo hecho: etapas 1 y 2 (2026-12-29)

`io/PcapReader` lee `.pcap` (µs y ns, los dos órdenes de bytes) y `.pcapng` (secciones,
interfaces con su `if_tsresol` y `if_tsoffset`, bloques de paquete), con Ethernet, Linux cooked
(SLL y SLL2) y etiquetas VLAN (`8100`, `88A8`) delante. `open`, `Record::open` (el registro
`rate`-ésimo de la captura), `info` y `analyze FILE` la abren. Prueba: `tests/pcap.cpp`, que
escribe las tramas byte a byte.

- **Registros.** Uno por flujo de SV (clave: `svID`, APPID y MAC de origen), con el alias, luego
  `ALIAS~2`, `ALIAS~3`...; y **un solo registro con todos los GOOSE** de la captura,
  `ALIAS~goose` (o `ALIAS` si no hay SV). En la propuesta era un registro por `gocbRef`; uno solo
  deja `soe` y `select` más cortos, y `meta.goose` guarda cada bloque de control aparte.
- **Tasa.** `smpRate` si viene; si no, donde `smpCnt` da la vuelta (65535 se lee como 96 kHz);
  si no, por las horas de la captura, redondeada a una tasa de la tabla 902 si cae a 1 %.
  `meta.sv.rate_from` dice cuál.
- **Índice de cada muestra.** Respecto de la última muestra que avanzó: el salto de `smpCnt`
  (con su vuelta, la de 96 kHz incluida) más los segundos enteros que dice la hora de captura.
  Lo perdido queda NaN; lo repetido y lo que llega tarde se cuentan (`duplicate`,
  `out_of_order`). Si el índice da más de 20 veces las muestras recibidas, se rechaza.
- **Escala.** `PhsMeas1` con escala fija de 61869-9: corriente ×0,001 (mA a A) y tensión ×0,01
  (cV a V). La propuesta hablaba de la escala de cada TVTR; sin SCL no hay otra, y es la de la
  norma.
- **Hora.** Con `smpSynch` ≠ 0 en la primera muestra: el segundo que cuenta `smpCnt` es el de
  la hora de captura redondeada; sin sincronía, la hora de captura y un aviso. La latencia
  (llegada de la trama menos la hora de su primera muestra) va en `meta.sv.latency` (mínimo,
  media, máximo); no se guarda la llegada de cada trama.
- **Calidad.** El orden de bits se reconoce por flujo (bit 0 primero, como 9-2 Amd 1, o último,
  como 9-2LE) y se anota. `invalid` es NaN; `questionable`, `test` y `substituted` son
  binarios `CH.q.questionable`, `CH.q.test`, `CH.q.substituted` solo si alguna vez ocurren; un
  canal inválido en todas las muestras no se escribe y `open` lo dice.
- **GOOSE.** Los booleanos de `allData` (también dentro de estructuras y arreglos:
  `goID.3.2`) son binarios por cambio: estado inicial del primer mensaje y una transición por
  `stNum` nuevo, en la hora `t` del publicador si su reloj está sincronizado, si no en la
  llegada (y aviso). Los demás tipos (doble punto, enteros, reales, textos) se saltan y se
  nombran: esperan a los tipos de la etapa 3. El registro va en una rejilla de 1 kHz sin
  canales analógicos, solo para tener inicio y duración; las transiciones quedan en su hora,
  fuera de la rejilla. `meta.goose` guarda por bloque: mensajes, cambios de estado, latencia,
  `timeAllowedtoLive`, las veces que pasó más de 2·TAL sin mensaje (`lapses`) y `simulation`.
  La pérdida de asociación se cuenta y se avisa, no se marca como binario.
- **Alinear.** SV y GOOSE de una captura quedan en la misma hora absoluta: `align --by
  abs-time` y `soe` los ordenan juntos.

### 20.9 Propuesta: el bus en vivo (2026-12-31, por conversar)

Nada de esto está hecho. Es la etapa 5 de 20.7, escrita para conversarla antes de programar.

**Qué.** Ver los Sampled Values y los GOOSE de un bus de proceso mientras pasan, como hoy se ve
una corrida de OpenHIL (§14.3): osciloscopio mientras corre, RMS y fasores en vivo, y al
congelar, un registro que se analiza. Comtrader solo escucha. No publica, no responde, no
manda nada a la red; publicar es de OpenHIL (20.1).

**Por qué va en Comtrader.** Es leer, analizar y graficar. El decodificador ya existe
(`io/PcapReader`), la vista en vivo también, y el reparto es el de siempre: el programa nativo
lee y la página muestra. Lo nuevo es solo de dónde salen las tramas.

**Lo que cuesta: sacar las tramas de la tarjeta.** SV (`88-BA`) y GOOSE (`88-B8`) son tramas
Ethernet sin IP: no llegan por un socket corriente, hay que pedirlas al sistema, y cada uno las
da a su modo.

| Sistema | Cómo | Qué pide |
|---|---|---|
| Linux | socket `AF_PACKET`, del sistema, sin bibliotecas | `CAP_NET_RAW`: `sudo`, o una vez `setcap cap_net_raw+ep` al programa |
| macOS | dispositivo `/dev/bpf*`, del sistema, sin bibliotecas | permiso de lectura sobre ese dispositivo |
| Windows | sus sockets crudos son solo IP: no dan la trama Ethernet | un controlador de captura instalado (Npcap, el de Wireshark) |

En ninguno puede un programa cualquiera escuchar toda la red: el permiso lo da el usuario, una
vez. Windows es el único que toca "sin dependencias" y "el usuario no instala nada". Además la
PC tiene que ver las tramas: son multidifusión de capa 2, así que va en la misma VLAN del bus
o en un puerto espejo del switch.

**Dos entradas, un decodificador.**

- **Una captura que crece**: un archivo `.pcap`/`.pcapng` que otro programa va escribiendo, o
  la entrada estándar. No pide permisos a Comtrader ni depende del sistema:

      tcpdump -i eth0 -U -w - 'ether proto 0x88ba or ether proto 0x88b8' | comtrader view --bus -

  En Windows lo mismo con `dumpcap` (viene con Wireshark). Es también el camino de las pruebas.
- **La interfaz**: `comtrader view --bus eth0`. Linux primero. Abre el socket solo para
  recibir.

El nombre `--bus` está por decidir (`--live` ya es el anillo de OpenHIL, y `capture` ya es otro
comando).

**Cómo llega a la página: como una corrida.** La página ya habla con `/api/live/info` y
`/api/live/stream` (§14.3). El servidor pasa a tener dos fuentes de tramas, el anillo o el bus,
y a la página le llega lo mismo:

- un flujo de SV es una corrida con `dt = 1/tasa`, sus canales (`Ia`, `Ib`, `Ic`, `In`, `Va`...
  con la escala de 20.8) y la trama `k` igual al índice de la muestra que da `smpCnt`;
- lo perdido es NaN, y lo que llega repetido o tarde se cuenta, como en 20.8;
- la hora de una muestra sale de `smpCnt` y `smpSynch`, no de cuándo llegó. La llegada sirve
  para la latencia, y en una PC esa medida es orientativa (la marca la pone el sistema, no la
  tarjeta);
- congelar da un registro con el `meta.sv` de 20.3, igual que abrir la captura.

**Lo que no cabe en la primera etapa.**

- **Varios flujos a la vez** son varias bases de tiempo en vivo: es la etapa 4 de §21 (un anillo
  por base), que no está hecha. Primero un flujo, elegido por `svID` (`--sv ID`) o el primero
  que llegue; los demás se nombran.
- **GOOSE en vivo**: son binarios por cambio. El anillo tiene lugar para palabras de estado por
  trama (`W`, hoy 0); irían ahí, sostenidos entre mensajes. Después de SV.
- **SCL** (20.6), **PTP** y marcas de hora de la tarjeta: no.
- **MMS** y publicar: nunca en Comtrader.

**Lo que hay que cambiar por dentro.** `PcapReader` lee la captura entera y arma los registros
al final. Para el vivo se parte en dos: quien entrega tramas de una en una (del archivo, de la
entrada estándar o del socket) y quien las decodifica y lleva la cuenta de cada flujo. `open`
de una captura queda igual, usando las dos partes.

**Pruebas.** Sin capturas reales en el repositorio, como hasta ahora. Un escritor de prueba
(hermano de `tests/ring_writer.cpp`) escribe a su ritmo una captura con las tramas que ya arma
`tests/pcap.cpp`, con pérdidas y desorden a propósito; `tests/viewer.js` sigue ese bus como
sigue una corrida. La entrada por interfaz se prueba con un par de interfaces virtuales donde
haya permiso, y se salta donde no.

**Etapas.**

1. Partir `PcapReader` (tramas, decodificador) sin cambiar lo que `open` hace.
2. `view --bus FILE|-`: un flujo de SV en vivo desde una captura que crece.
3. `view --bus IFACE` en Linux.
4. GOOSE en vivo, y varios flujos con la etapa 4 de §21.
5. macOS. Windows: usar Npcap si está instalado, cargado al arrancar y sin exigirlo para
   compilar; o quedarse con `dumpcap`. Sin instalar nada, Windows captura a archivo con
   `pktmon` y lo convierte a `.pcapng` (`pktmon etl2pcap`): eso se abre, pero no es en vivo.

**Por decidir.** El nombre de la opción; si el permiso en Linux se documenta con `setcap` o
solo con `sudo`; si un flujo sin sincronía (`smpSynch` = 0) se muestra con la hora de llegada
o no se muestra; y si la etapa 3 espera a tener un bus real donde probarla.

### 20.10 Lo hecho: etapa 1 del bus en vivo (2026-12-31)

`io/PcapReader` quedó partido en dos, sin cambiar lo que `open` hace:

- **`io/ProcessBus`** (nuevo), lo que también usará quien siga un bus mientras corre:
  - `bus::Frames`: las tramas de un `.pcap` o `.pcapng`, de una en una y **según llegan sus
    bytes**. `take(p, n, last, f)` entrega a `f` las tramas enteras que hay en esos bytes y
    dice cuántos bytes tomó; lo que sobra es una trama que no llegó entera, y se le vuelve a
    dar con lo que siga. Guarda entre llamadas lo que la captura ya dijo (orden de bytes,
    enlace, interfaces de la sección). Una trama a medias no es falta mientras la captura
    llega; con `last`, es una captura cortada (`count.cut`).
  - `bus::Decoder`: `frame(fr)` lee una trama y deja sus Sampled Values en `streams` y sus
    GOOSE en `blocks`, en el orden en que cada flujo apareció. Es el código que había
    (`payloadOf`, BER, `readSv`, `readGoose`), movido sin tocar.
- **`io/PcapReader`**: abre el archivo, le da todos sus bytes de una vez a `Frames` con
  `last`, y arma los registros (`svRecord`, `gooseRecord`) como antes.

Comprobado: los 22 archivos que `open` escribe de `sv.pcap` y `sv.pcapng` (los de
`tests/pcap.cpp`) son iguales byte a byte antes y después. La prueba gana cuatro
comprobaciones: cada captura leída en trozos de 1, 7, 61 y 4096 bytes da las mismas tramas y
las mismas muestras que leída entera; y sin sus últimos 5 bytes da una trama menos, y solo
cuenta como cortada cuando se dice que terminó.

Queda para la etapa 2: `Decoder` guarda todas las muestras de cada flujo, que es lo que un
archivo pide; quien siga un bus tendrá que ir sacándolas, o no cabría una hora de bus.

### 20.11 Lo hecho: etapa 2 del bus en vivo (2026-12-31)

`comtrader view --bus FILE|-` sigue un flujo de Sampled Values en una captura que crece, y la
página lo muestra como muestra una corrida.

**El servidor, con dos fuentes.** `app/LiveSource.hpp` dice qué es una corrida para
`/api/live/info` y `/api/live/stream` (`live::Run`: su paso, sus canales, `head`, `copy`,
`current`). El anillo de OpenHIL es una (`RingRun`, sobre `live::Ring`, sin cambios) y el bus
es otra (`app/LiveBus`). `liveStream` es el mismo código para las dos: a la página le llegan
los mismos bloques `OHB1`. Por eso `--bus` funciona también en Windows, donde `--live` no.

**`app/LiveBus`.** Un hilo lee la captura con `read` (lo que haya, sin esperar a llenar un
búfer), se la da a `bus::Frames` y `bus::Decoder` (20.10), y después de cada trozo saca las
muestras del flujo elegido y suelta lo demás (los otros flujos y los GOOSE se cuentan y se
nombran; la memoria no crece). Las muestras van a un anillo propio, en memoria del proceso:

- **Trama `k`** = la muestra `k` desde la primera vista, contada con `samplesBetween` (el
  paso de `smpCnt` y, para los segundos enteros que un paso esconde, el reloj de la captura):
  la misma cuenta que hace `open`, ahora compartida en `io/ProcessBus`.
- **Lo perdido** es una trama de NaN; lo que llega tarde se pone en su sitio si su trama sigue
  en el anillo, y se cuenta; lo repetido se cuenta y se descarta.
- **La tasa**: `smpRate`; si no viene, donde `smpCnt` da la vuelta (hasta un segundo de espera,
  y la página lo dice); si en dos segundos no hubo vuelta, o la captura terminó, por el reloj
  de la captura.
- **La hora** de la trama 0: la de `smpCnt` si el flujo viene sincronizado (`hourOf`); si no,
  la de la captura, y la página lo dice. Es lo que hace `open`; queda así mientras no se decida
  otra cosa (era una de las preguntas de 20.9).
- **Un archivo** se sigue como `tail -f`: no termina. Si se empieza de nuevo (otro archivo con
  ese nombre, o más corto que lo leído), es otra corrida. **La entrada estándar**: su final es
  el de la corrida, y la página congela sola, como con una corrida que termina.
- Un salto atrás de más de dos segundos no es una trama tardía: es el flujo (o el reloj) que
  empezó de nuevo, y es otra corrida.
- El anillo guarda 70 s, y no más de 64 MB.

**La página**, cuatro cosas: el manifiesto dice `live.bus`, y con eso el texto de espera es
el motivo que da el servidor y la orden que se copia es `view --bus`; junto al registro, el
flujo (`svID`, `APPID`, variante) y los que no se siguen; al congelar, `meta.sv` con lo que
no cambia del flujo y las muestras y las perdidas del tramo; y las estadísticas del tramo
congelado saltan los NaN (antes no los había).

**Lo que difiere de abrir la captura**, a propósito y dicho en el README: las banderas de
calidad (`IA.q.test`) y los GOOSE no se ven en vivo (los GOOSE sí desde 20.13); un canal
inválido en todas sus muestras se queda, vacío, porque en vivo no se sabe que lo será siempre;
y una trama tardía que la página ya leyó como perdida se queda NaN en la página.

**Pruebas.** `tests/bus_writer.cpp` escribe a su ritmo una captura que crece, con las tramas
de `tests/pcap_frames.hpp` (lo que antes armaba `tests/pcap.cpp` para sí): pérdidas, desorden,
segundo flujo, GOOSE y VN inválido a pedido. `tests/view_serve.sh` sigue el bus por el servidor
(la espera, lo que no es captura, el flujo y sus cuentas, la captura empezada de nuevo, `--sv`,
la entrada estándar y su final). `tests/viewer.js` lo sigue en la página: el flujo, sus
conjuntos trifásicos, lo perdido, congelar, la falla, `meta.sv`, y que el tramo congelado mide
lo mismo que la captura abierta con `comtrader open`.

**Queda.** `capture --bus` (tomar un tramo por disparo, sin página); la etapa 3 (la interfaz
en Linux), que solo agrega de dónde salen los bytes.

### 20.12 Lo hecho: etapa 3 del bus en vivo (2026-12-31)

`comtrader view --bus eth0`, en Linux: Comtrader escucha la interfaz sin otro programa.

- **Qué nombre es qué.** `-` es la entrada estándar; un nombre que es una interfaz de este
  equipo y no un archivo es la interfaz; lo demás es una captura, que puede no estar todavía.
  Un nombre suelto que no es archivo ni interfaz ni termina en `.pcap`/`.pcapng` es un error,
  dicho con las interfaces que hay (no un archivo que se espera para siempre).
- **El socket** (`listenTo`, en `app/LiveBus.cpp`): `AF_PACKET`, crudo, atado a la interfaz,
  abierto solo para recibir. Se crea sin protocolo y se le pone el filtro antes de atarlo, así
  no entra nada antes del filtro.
- **El filtro** lo aplica el núcleo: solo `88-BA` y `88-B8`, también detrás de una etiqueta
  VLAN. Al programa no le llega nada más de lo que pasa por la interfaz. (Con dos etiquetas
  seguidas no pasa; `open` de una captura sí las lee.)
- **Promiscuo** mientras el socket vive (`PACKET_MR_PROMISC`, se quita solo al cerrarlo): las
  tramas son multidifusión y no van dirigidas a este equipo.
- **La hora de llegada** la pone el núcleo a cada trama (`SO_TIMESTAMPNS`), no el programa
  cuando la lee. Sirve para la latencia y para los segundos enteros; la hora de la muestra
  sigue saliendo de `smpCnt`.
- **El permiso.** Abrir el socket pide `CAP_NET_RAW`. Sin él, el programa no arranca y dice
  las tres salidas: `sudo`, `setcap cap_net_raw+ep` al programa una vez, o dejar que `tcpdump`
  escuche y seguir su salida. Con el socket abierto, **el permiso se suelta** (`capset`, antes
  de crear ningún hilo): el servidor de la página corre sin él.
- **En la interfaz de bucle local** cada trama se ve dos veces, al salir y al llegar: se toma
  la que llega.
- **De ahí en adelante es la etapa 2**: las tramas van a `bus::Decoder` y al mismo anillo. La
  interfaz no termina; si se cae, se la sigue oyendo cuando vuelve.

**Pruebas.** `tests/bus_writer` con `@lo` envía las tramas por la interfaz de bucle local
(es un programa de prueba; Comtrader no envía). `tests/view_serve.sh` escucha `lo`: el flujo,
todas las muestras, las perdidas, las tardías, ninguna repetida, los GOOSE contados, que el
filtro no deja pasar nada más (la propia conversación con el servidor pasa por `lo`), y que el
proceso ya no tiene `CAP_NET_RAW`. Donde no hay permiso (la integración continua), se salta y
lo dice.

**No probado**: una tarjeta de red real ni un bus real; solo el bucle local. Lo que el bucle
local no ejercita: el modo promiscuo, la etiqueta VLAN que la tarjeta quita o deja, y la carga
de un bus de verdad (96 kHz, varios flujos).

**Queda.** Etapa 4 (GOOSE en vivo: 20.13; varios flujos), etapa 5 (macOS por `/dev/bpf`; Windows).

### 20.13 Lo hecho: GOOSE en vivo (2026-12-31)

La mitad de la etapa 4 que no depende de §21: los booleanos de los GOOSE que pasan junto al
flujo seguido se ven como binarios de la corrida.

**Cambio respecto de 20.9: no van en palabras de estado.** La propuesta decía ponerlos en las
palabras de estado de cada trama, sostenidos entre mensajes. No sirve, por dos razones:

- un cambio quedaría en la muestra, y a 4800 Hz eso es redondear hasta 208 µs una hora que el
  publicador da con más detalle;
- un GOOSE llega cuando llega, no con la muestra de su instante: el servidor tendría que
  corregir tramas que la página ya leyó, y el cambio quedaría donde llegó, no donde ocurrió
  (unos milisegundos de error, distintos cada vez, justo en lo que se mide: el tiempo de
  disparo).

Las palabras de estado siguen siendo el lugar de los binarios **por muestra** (los de
OpenHIL, que nacen con la trama). Los GOOSE son binarios **por cambio, con su hora**, que es
como el formato guarda un binario (`digital.json`) y como `open` los lee de la captura (20.4).

**Cómo viajan.** Tres piezas, en `app/LiveSource.hpp` para cualquier fuente:

- la corrida tiene un **sello** (`stamp`) que avanza cuando hay un binario más, un cambio más
  o algo nuevo que decir de un bloque de control;
- el sello va en la cabecera de cada bloque del flujo (los 4 bytes que eran 0), y un bloque
  sale enseguida cuando el sello cambia aunque no haya muestras;
- `/api/live/events?from=N` da los binarios que hay (nombre y valor inicial) y los cambios
  desde el número `N`, cada uno `[binario, t, valor]` con `t` en segundos desde la trama 0.

La página pide los cambios cuando ve otro sello, antes de atender el fin de la corrida: lo que
se congela los tiene todos. El anillo de OpenHIL da sello 0 y nada cambia para él.

**La hora de un cambio** (`Pass::when`). Es la `t` del mensaje. Pero la PC que escucha puede
estar a segundos del reloj del bus, así que se hace como con las muestras (`hourOf`): de `t`
sale la fracción, y **qué segundo es** lo dice la llegada, puesta contra las muestras que
llegaron por entonces. Sin `t` sincronizada, o con un flujo sin sincronía, queda la llegada.
(`open` de una captura usa `t` tal cual: ahí no hay flujo contra el cual ponerla.)

**Qué es un cambio.** El primer mensaje de un bloque dice sus booleanos y cómo están; un
mensaje con otro `stNum` trae un cambio para cada booleano que ya no vale lo mismo; el mismo
`stNum` es una retransmisión. Lo que no es booleano no se muestra (se dice cuántos miembros
hay y cuántos son booleanos). El servidor guarda los últimos 60 000 cambios; al soltar los
viejos, el valor inicial de cada binario pasa a ser el último soltado.

**Lo que un suscriptor habría visto**, dicho en la página junto al flujo: el bloque
(`goID`, `APPID`), **simulado** si algún mensaje trae la marca (un disparo de ensayo no debe
leerse como real), y **callado** si no llega mensaje en más de dos veces su tiempo de vida,
medido con el reloj de la captura (la hora de la última trama, no la de la PC: vale igual para
un archivo que se reproduce).

**En la página.** Los binarios de la corrida se muestran todos desde que aparecen (hasta
ocho), cambien o no: el que se espera todavía no cambió. Al congelar, el registro lleva
`digital.json` con el tramo (lo anterior al tramo pasa al valor inicial) y `meta.goose` con
lo que no cambia de cada bloque; `analyze` los pone contra la falla como a cualquier binario.

**Pruebas.** `tests/bus_writer` con `t` envía los GOOSE de una protección (arranque 20,3 ms
tras la falla y disparo a 45,1 ms, fuera de la rejilla de muestras a propósito, cada cambio
repetido dos veces), `s` los marca simulados y `h` los calla tras el disparo.
`tests/view_serve.sh`: los cambios y su hora por la entrada estándar y por la interfaz de
bucle local, simulado, callado, sin lapsos, el sello en el bloque. `tests/viewer.js`: las
filas antes del cambio, la hora de cada cambio a 2 µs, el registro congelado con sus binarios
y `meta.goose`, `analyze` con los milisegundos tras la falla, y los mismos instantes que da
`open` de la captura.

**No hecho.** Un bus con GOOSE y sin Sampled Values no se ve en vivo: la corrida es el flujo
(haría falta una corrida sin canales). Las banderas de calidad siguen sin verse en vivo.
Miembros que no son booleanos (enteros, cadenas de bits como la posición de un interruptor).
La latencia del GOOSE se calcula como en `open` (llegada menos `t`) y vale lo que valga el
reloj de la PC.

**Queda.** Varios flujos (con la etapa 4 de §21), etapa 5 (macOS por `/dev/bpf`; Windows).

---

## 21. Propuesta: varias bases de tiempo en un registro (2026-12-30, por conversar)

Era la propuesta para conversarla antes de programar. Las etapas 1 (formato y lectura), 2
(figuras y página) y 3 (salidas y `resample`) están hechas; 21.11 y 21.12 dicen cómo
quedaron y en qué se apartan de lo propuesto. Faltan la 4 (en vivo) y la 5 (biblioteca).

### 21.1 El caso

CTP resuelve partes del circuito con pasos distintos: la red a un paso, un convertidor a otro
mucho menor. De una corrida salen entonces unos pocos grupos de señales, cada grupo con su
tasa, todos sobre el mismo reloj. Hoy Comtrader supone una tasa por registro, en disco y en
vivo:

- `meta.json` dice un `sample_rate` y un `time` (inicio, paso, muestras) para todas las
  señales crudas del registro. Solo una derivada puede anotar los suyos (`sample_rate`,
  `start` en su entrada: una serie de fasores sale a otro paso y empieza después).
- El anillo de una corrida (§14.3) tiene un `dt` en su cabecera para todos sus canales.

Con dos pasos, hoy la corrida tendría que escribir todo al paso menor, repitiendo los valores
de la parte lenta: gasta lugar, y la señal lenta parece muestreada más fino de lo que fue.

### 21.2 Cómo lo hacen COMTRADE y otros formatos

- **COMTRADE no tiene canales a tasas distintas.** Sus varias tasas (`nrates`, y por cada una
  `samp, endsamp`) son trechos sucesivos: todos los canales a una tasa hasta una muestra, y
  desde ahí todos a otra. Cada fila del `.dat` trae todos los canales. Un equipo que registra
  a dos tasas escribe dos archivos.
- **Los formatos de medición que sí lo tienen** lo hacen con grupos de canales dentro de un
  archivo, cada grupo con su tiempo: MDF4 (ASAM, automotriz) y TDMS (National Instruments).
  Es el mismo caso: pocos grupos, cada uno uniforme.
- **Sampled Values** da una tasa por flujo (`smpRate` de cada `svID`); §20.3 hace un registro
  por flujo, y eso se queda: otro equipo, otro reloj.

### 21.3 Tramo y base de tiempo

Son dos cosas, y conviene no mezclarlas:

- **Tramo**: las mismas señales en otro trecho de tiempo, a otra tasa. Es lo que trae COMTRADE
  con `nrates > 1`. Sigue siendo **otro registro** (`ALIAS~2`, §5.3): si fuera el mismo, `VA`
  estaría dos veces.
- **Base de tiempo**: otras señales sobre el mismo tiempo, a otro paso. Es el caso de CTP. Va
  en **el mismo registro**: una corrida es un caso y un reloj; la estación, la corrida, la
  alineación (§7) y el historial se dicen una vez, y `r.INV.a.i` y `r.BUS.a.v` se piden igual,
  sin que quien las pide tenga que saber a qué paso se resolvió cada una.

**El formato es uno para los dos** (decidido 2026-12-30): el nativo de CTP es el nativo de
Comtrader. Lo que aquí se decide (el nombre del bloque, la versión, qué lleva cada señal) lo
escribe CTP y lo lee Comtrader, sin capa de por medio; por eso cada punto de 21.9 se decide
una vez y para los dos, y lo que cambie del formato hay que llevarlo también al escritor de
CTP. Aquí queda la especificación y `tests/store_writer.cpp` la ejercita.

No se le llama grupo: en `meta.json`, `groups` ya son las ternas (`BUS.v` con a, b, c). Aquí
se llama `clocks` (decidido 2026-12-30), y `clock` lo que dice cada señal.

### 21.4 El formato

```json
{
  "format": "comtrader-meta",
  "version": 2,
  "record": "run7",
  "clocks": {
    "net":  { "type": "uniform", "start": 0, "step": 5e-5, "samples": 200000 },
    "fast": { "type": "uniform", "start": 0, "step": 2e-6, "samples": 5000000 }
  },
  "duration": 10.0,
  "analog": {
    "BUS.a.v": { "file": "BUS.a.v.f64", "dtype": "<f8", "samples": 200000,  "unit": "V", "clock": "net" },
    "INV.a.i": { "file": "INV.a.i.f64", "dtype": "<f8", "samples": 5000000, "unit": "A", "clock": "fast" }
  }
}
```

- **`clocks`**: nombre → modelo de tiempo, con los mismos campos que hoy tiene `time`
  (`uniform` con `start`, `step`, `samples`; `explicit` con su `file`, que sería
  `time.<clock>.f64`). Los nombres los pone quien escribe el registro.
- **Los pasos de una corrida de CTP** (decidido 2026-12-30): la relación entre ellos es entera
  (50 µs y 2 µs) y todas las partes empiezan en el mismo instante. Cada muestra de una base
  lenta coincide entonces con una de la rápida. Es lo que se espera de `clocks` de una corrida;
  el formato no lo exige (un registro de otro origen puede no cumplirlo), y `info` dice si se
  cumple.
- **Cada señal cruda dice su `clock`.** Una derivada dice su `clock` o, como hoy, su propio
  `sample_rate` y `start` (una serie a su paso no es una base de la corrida).
- **Muestreadas igual** pasa a tener una definición: dos señales de la misma base van muestra
  a muestra. Es lo que pide un cálculo (`calc`) y lo que hoy se comprueba comparando tasa,
  inicio y largo.
- **Un registro de hoy es un registro de una base**: sigue con `time` y `sample_rate`,
  `version` 1, y se lee como siempre. Lo escrito hasta ahora no cambia.
- **Un registro con más de una base** lleva `clocks` y `version` 2, y no lleva `time` ni
  `sample_rate` del registro: no hay una tasa que decir. `duration` y el inicio son los del
  conjunto. Hoy ningún lector mira `version`: un programa anterior leería las señales de la
  segunda base con la tasa de la primera, sin avisar. Lo primero a programar es que el lector
  rechace una versión que no conoce.
- **Los archivos de las señales no cambian** (`.f32`/`.f64`, sin cabecera, uno por señal): por
  eso el cambio cabe en `meta.json`.
- **Digitales** (`digital.json`): sus transiciones ya están en segundos, no en muestras. No
  cambian.

### 21.5 Los comandos

Lo que mide ya trabaja por columna: `store::readColumn` da a cada una su tasa y su inicio, y
ahí se resuelve el `clock`. Lo que sigue es lo que hoy lee la tasa o el tiempo del registro, o
toma varios canales muestra a muestra. La primera columna dice si se miró el código (sí) o si
falta mirarlo (no).

| | Comando | Hoy | Con varias bases |
|---|---|---|---|
| sí | `store::readColumn` | tasa del registro, o la de la entrada | la de su `clock` |
| sí | `info`, `status` | una tasa y una duración | las bases, con su paso y sus muestras |
| no | `channels` | nombre y unidad | también su base |
| sí | `plot`, `look`, `report` | el trecho del registro sale de `time` | el del conjunto de bases; cada traza ya se dibuja con su tasa |
| sí | `table` | inicio y fin de `time` | los del conjunto; cada señal se lee en el instante pedido |
| sí | `soe`, `events`, `timing` | segundos; los decimales salen de la tasa | los de la base más rápida |
| sí | `export --comtrade`, `--cff` | un `.cfg`/`.dat` | uno por base: `PREFIX.<clock>.cfg`, con la misma hora de inicio |
| no | `export --csv`, `samples` | una fila por muestra | un archivo por base |
| sí | `compare` | rechaza tasas distintas | igual; compara base con base |
| sí | `calc` | rechaza canales no muestreados igual | igual, por base |
| no | `sequence`, `power`, `impedance`, `locate`, `analyze`, `phasor --abc` | toman V e I muestra a muestra | comprobar la base de cada uno y rechazar la mezcla, diciendo `resample` |
| no | `stats`, `phasor`, `intervals` | un canal | sin cambio |
| no | `align`, `window` | un desfase y una ventana, en segundos | sin cambio: valen para todas las bases |
| sí | `view` (la página) | columnas con su tasa; la cabecera dice una | la cabecera dice las bases; lo demás, por revisar |
| sí | `lib/Record` (`sampleRate()`) | la del registro | la de la única base; por canal cuando hay más (interfaz por decidir) |
| no | `capture` | un anillo, un registro | 21.7 |

Los lectores de otros programas (`.pl4`, PSCAD, PowerFactory, CSV, MAT) siguen dando una base.

### 21.6 Mezclar bases

Aparece en la frontera entre las partes: una potencia con la tensión del lado lento y la
corriente del lado rápido. No se hace solo: llevar una señal a la rejilla de otra cambia el
resultado según cómo se haga, y eso lo decide quien mide.

- `resample REC.CH --to CLOCK [--hold | --linear] [--as NAME]`: una derivada en la base de
  destino, con su procedencia. Es el `resample` que §7 y §19 ya anotaban como fase futura.
- **De lenta a rápida**, con pasos en relación entera y el mismo inicio: `--hold` retiene el
  último valor y no inventa nada; es lo que la parte rápida vio de la lenta durante la
  corrida, y es lo que se hace si no se dice otra cosa. `--linear` interpola, para quien
  quiera la señal lenta sin escalones.
- **De rápida a lenta**: la muestra que coincide existe siempre, y tomarla es exacto. Promediar
  el paso lento es otra medida (quita el rizado del convertidor): se pide aparte. Por
  conversar, con un caso delante.
- Si las bases no cumplen la relación entera o el mismo inicio, `resample` lo dice y pide
  `--linear`.
- En la página, igual que en la terminal: un cálculo se ofrece sobre canales de una base.

### 21.7 En vivo: un anillo por base

Cada parte del circuito escribe a su paso, sin esperar a las otras: un anillo por base, cada
uno como el de hoy (§14.3), con su `dt` y sus canales. El formato del anillo es de OpenHIL
(`hil/ring.h`); lo que sigue es lo que Comtrader necesita leer, y los lugares en la cabecera
se fijan allá.

- **De la misma corrida**: el mismo `run` y el mismo `epoch_ns`, que la cabecera ya tiene.
- **El nombre de la base**, en la cabecera: es el `clock` del registro que queda al congelar o
  capturar.
- **El origen**: la trama `k` de cada anillo está en `k·dt`, como hoy: todas las partes
  empiezan en el mismo instante (21.4), así que no hace falta un `t0` por anillo.
- **Cómo se encuentran**: `openhil.<NAME>` sigue siendo el anillo de la corrida, para que un
  lector de hoy siga sirviendo, y su cabecera dice cuántas bases hay y sus nombres; los demás
  serían `openhil.<NAME>.<clock>`. La otra salida, que el lector busque en `/dev/shm` lo que
  empiece igual y compare `run`, obliga a adivinar. Por decidir con OpenHIL.
- **El servidor** (`view --live`): `/api/live/info` dice las bases; las tramas, una respuesta
  por base o una sola con todas, por decidir.
- **La página**: hoy sigue una corrida con una tasa (`S.live`). Pasa a un registro vivo con
  varias bases, cada una con lo que retiene; RMS, fasores, secuencias y cálculos, por base.
  Congelar da un registro con sus `clocks`.
- **`capture`**: dispara con un canal de una base y toma el mismo trecho de tiempo de todas.
- **La prueba**: `tests/ring_writer.cpp` escribe dos anillos, a 4 kHz y a 100 kHz.

### 21.8 Lo que no cambia

- Un archivo por señal, sin cabecera; el registro de una base, tal como está.
- Un registro por tramo de un COMTRADE, y por flujo de Sampled Values.
- La frecuencia es de cada lugar, no de la base ni del registro.
- Comtrader lee: no pide a la corrida que escriba a otro paso, ni sabe qué parte del circuito
  es cada base.

### 21.9 Por decidir

1. ~~El nombre: `clocks`/`clock`, u otro (`rates`, `timebases`).~~ **Decidido 2026-12-30**:
   `clocks` el bloque del registro y `clock` en cada señal.
2. ~~Si la relación entre los pasos es siempre entera y los inicios coinciden.~~ **Decidido
   2026-12-30: sí a las dos** (21.4, 21.6, 21.7).
3. Los digitales al exportar a COMTRADE: en el par de la base más rápida (su instante se
   redondea menos), en todos, o donde se diga. **Hecho con la primera (21.12), por
   confirmar**: es una línea de `partsOf` en `CommandsExport.cpp`.
4. El anillo: los nombres de los anillos y dónde va el de la base en la cabecera (con OpenHIL).
5. ~~Si CTP escribe el registro con varias bases directamente, o un registro por base que
   `open` junta.~~ **Decidido 2026-12-30**: el formato nativo de CTP es este mismo, así que CTP
   escribe un registro con sus `clocks` y Comtrader lo lee tal cual; nada se junta al abrir.
6. `lib/Record`: cómo da la tasa cuando hay más de una.

### 21.10 Etapas

1. **Formato y lectura.** `clocks` en `meta.json`, el lector rechaza la versión que no conoce,
   `readColumn`, `info`, `channels`, `status`. Los comandos que toman varios canales muestra a
   muestra comprueban la base. `tests/store_writer.cpp` escribe un registro con dos bases.
2. **Figuras y página sobre registros.** `plot`, `look`, `report`, `table`, `view`.
3. **Salidas y `resample`.** `export` (un par COMTRADE por base, CSV, PKG), `samples`.
4. **En vivo.** Primero la especificación del anillo, con OpenHIL; luego servidor, página y
   `capture`, probados con dos anillos del escritor de prueba.
5. **Biblioteca.** La interfaz de `lib/Record`.

### 21.11 Lo hecho: etapa 1 (2026-12-30)

- **El lector** (`store/Store`): `kMetaVersion` es 2. `store::readMeta` lee `meta.json` y lo
  pasa por `checkMeta`, que rechaza una versión mayor que la que conoce, un `clock` sin paso o
  que no es `uniform`, una señal en un `clock` que el registro no tiene, y una señal con
  archivo que no dice su `clock` cuando hay más de uno. `open` de un store que no pasa no deja
  nada en el proyecto. Todos los comandos leen por ahí (`metaFromStore`).
- **`readColumn`** da a cada señal el inicio y la tasa de su `clock`. `store::clocksOf` y
  `clockOf` son lo que usan los demás. La tasa de un paso escrito como `1e-05` se da como
  100 000 Hz y no como 99999.99999999999.
- **`open`, `info`, `channels`**: `open` dice las bases (`2 clocks: net 2001 samples @ 10000
  Hz, fast 20001 samples @ 100000 Hz`); `info` las lista con sus canales y dice si los pasos
  están en relación entera desde un mismo inicio (`clocks`, `clocks_aligned` en `--json`), y no
  da `sample_rate` ni `samples` del registro cuando hay más de una; `channels` pone la base de
  cada canal. `status` no dice tasas: no cambió.
- **Lo que mide cada canal en un instante sirve entre bases**, y no hubo que tocarlo: `phasor`,
  `sequence`, `power`, `locate`, `stats`, `intervals`, `table`. Cada fasor sale de su columna,
  en el tiempo del proyecto. La tabla de 21.5 decía que había que rechazarlos; no es así.
- **Lo que toma los canales muestra a muestra rechaza dos bases** y las nombra (`P.a.v (clock
  net, 10000 Hz) and INV.a.i (clock fast, 100000 Hz) are not sampled alike`): `calc` y
  `analyze` ya lo comprobaban; `impedance` y `phasor --series --abc` no, y combinaban los
  fasores por su índice. Con una tasa por registro no se notaba; con dos, `impedance` daba
  393 Ω donde eran 188 Ω, sin avisar. Ahora comprueban (`requireAlike`), también entre
  registros alineados.
- **Lo que se guarda queda en la base de lo que lo produjo**: las series de `phasor` y `calc`
  llevan su tasa e inicio, como antes; `import` toma el `clock` de sus `--from`, y lo rechaza
  si son de dos.
- **`export`** rechaza un registro de varias bases y lo dice, hasta la etapa 3: antes de esto
  escribía un CSV con solo la cabecera.
- **Figuras y página** (etapa 2): `plot`, `look`, `report` y la página ya dibujan las dos bases
  sobre un tiempo, porque cada traza lleva su tasa; falta lo de 21.5 (el trecho del registro,
  la cabecera de la página) y revisarlos uno por uno.
- **Las pruebas**: `tests/store_writer.cpp` escribe `multi.store` (la red a 10 kHz y las
  corrientes de un convertidor a 100 kHz, con rizado de 5 kHz); `tests/clocks.sh` lo abre, mide
  en cada base y entre bases, comprueba los rechazos, los registros que no se leen, y que un
  registro de una base se lee igual escrito con `time` (versión 1) o con un `clock` (versión 2).
- **Para CTP**: escribir `clocks` y `clock` como en 21.4, con `version` 2 cuando hay más de
  una base; y, si CTP lee registros, rechazar una versión que no conoce.

### 21.12 Lo hecho: etapas 2 y 3 (2026-12-30)

**Etapa 2, figuras y página.**

- `store::spanOf(meta)` da lo que cubre un registro (del primer instante de sus bases al
  último) y `store::fastestRate(meta)` la tasa de la más rápida. `plot`, `look`, `report`,
  `table`, `timing` y `soe` los usan en vez de leer `time` cada uno: el trecho de un digital,
  el recorte de la página de la falla, la validez de una fila de `table` y los decimales de
  un instante salen del conjunto de bases.
- `report` dice la tasa de cada base (`sampled at 10000 Hz (net) and 100000 Hz (fast)`).
- La página: la cabecera dice la tasa de cada base, el trecho del registro es el del conjunto
  de bases (y no solo el de los canales mostrados), y cada traza se dibuja con las muestras
  de la suya. `tests/viewer.js` lo comprueba con `multi.store`.

**Etapa 3, salidas y `resample`.**

- `resample REC.CH,... --to CLOCK [--hold | --linear] [--as NAME]` escribe una derivada en
  la base de destino (`clock` en su entrada, `producer` con el modo, `derived_from`). A una
  base más lenta toma la muestra que cae en cada instante; a una más rápida retiene cada
  muestra durante su paso; `--linear` traza una recta entre dos. Sin relación entera o sin
  el mismo inicio, pide `--linear`. Donde el origen no cubre el destino queda NaN y se dice.
  El nombre por defecto es `CH_CLOCK`. Promediar el paso lento sigue sin hacerse (21.6).
- Medido en la prueba: retenida de 10 kHz a 100 kHz, una tensión de 50 Hz queda 0,81° tarde
  (0,45 del paso lento, en promedio); con `--linear`, 0,00°. Es la razón de no hacerlo solo.
- `export`: una salida por base con el nombre de la base (`PREFIX.<clock>.cfg/.dat`,
  `FILE.<clock>.cff`, `analog.<clock>.csv`), solo de las bases con alguna señal elegida. Los
  dos pares de la prueba pasan `check` y se leen de vuelta con el mismo fasor. Los digitales
  van con la base más rápida (21.9, 3: por confirmar). `--pkg` copia `clocks` al manifiesto
  y dice el `clock` de cada señal. Un registro de una base se escribe como antes.
- `clockOf` da por señal de una base a la serie guardada con su tasa e inicio cuando tiene
  las muestras de esa base una por una (un cálculo a lo largo de sus señales): así entra en
  el archivo de esa base.

**Errores que salieron al probar, anteriores a las bases:**

- `samples` solo leía registros COMTRADE y `.pl4`: con uno que vive en el formato propio (una
  corrida de CTP, un `.cev`, un CSV) respondía `cannot open`. Ahora lee del registro, toma
  los nombres con puntos y los grupos como los demás comandos, y pide canales de una base.
- `export` escribía una serie guardada a otra tasa (un fasor cada cuarto de ciclo, 36
  puntos) como un canal más del archivo, de 2001 muestras. Ahora la deja fuera y lo avisa.
- `export --comtrade` en 2013 escribía vacía la unidad de una señal sin unidad (la salida de
  un control), y el archivo no pasaba el `check` del propio programa (5.3.3: un carácter al
  menos). Ahora escribe `-` y lo avisa, como ya hacía en 1999.
