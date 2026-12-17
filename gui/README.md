# ReSDHLT GUI

Compilador de mapas para CS 1.6 con interfaz gráfica, tema oscuro, y una
explicación de qué hace cada opción al pasar el mouse por encima.

Hecho en Rust con [egui](https://github.com/emilk/egui). Un solo ejecutable, sin
instalador ni runtime.

---

## Estado

Compila y corre con `eframe 0.28.1` en Windows, sin warnings.

Si tocas algo y no compila, los errores de Rust son precisos: casi siempre es un
tipo o un nombre de método.

---

## Compilar

Necesitas Rust: https://rustup.rs

```powershell
cd gui
cargo run --release
```

El ejecutable queda en `gui/target/release/resdhlt-gui.exe`.

En Linux, egui necesita las librerías de desarrollo de X11/Wayland:

```sh
sudo apt install libxcb-render0-dev libxcb-shape0-dev libxcb-xfixes0-dev \
                 libxkbcommon-dev libssl-dev
```

## Usar

1. Arrastra el archivo de Hammer o J.A.C.K. a **Compilar** o usa **Ctrl+O**.
2. Elige **Borrador** para probar, **Recomendado** para editar, **Publicar** para sombras suaves o **Cine** para máximo detalle.
3. Revisa **Guardar en**. Pulsa **Compilar mapa** o **F5**. **Esc** cancela.
4. Al terminar, pulsa **Abrir carpeta** para encontrar el BSP. **Registro** muestra los detalles y sugerencias ante errores.

En **Ajustes** se conservan las rutas de herramientas, WADs, parámetros de juego y los controles CSG, BSP, VIS y RAD.

![Inicio de ReSDHLT](../media/workspace.png)

### Proyectos

Un proyecto es un nombre (`zm_hola`) con su `.map`, sus carpetas y **todas** las
opciones de las demás pestañas. Se abre y queda listo para compilar.

- **Guardar como proyecto** toma lo que tengas cargado en ese momento. Si dejas
  el nombre vacío, usa el del mapa: `zm_hola.map` → `zm_hola`.
- Doble click en la lista lo abre; también está el botón **Abrir**.
- **Renombrar**, **Duplicar**, **Borrar** (con confirmación) y **Actualizar con
  lo actual**. Borrar quita el proyecto de la lista y no toca ningún archivo.
- **Se guarda solo.** Cualquier cambio de opción con un proyecto abierto se
  escribe en él; el archivo se actualiza poco después del último cambio, así que
  arrastrar un slider es una escritura y no cientos. También se guarda al
  compilar y al cerrar. La barra inferior muestra el proyecto abierto y si está
  guardado.
- Al abrir la GUI vuelve el último proyecto que usaste.
- La lista muestra los proyectos en varias columnas, sin scroll propio: la
  página entera scrollea. Click elige, doble click abre, y cada fila tiene su
  botón **Abrir**. Con más de 8 proyectos aparece un filtro por nombre o mapa.
- El explorador de archivos aparece a la derecha o debajo según el espacio disponible.
- **Carpeta del proyecto**: lista lo que hay ahí ahora mismo — el `.bsp`, y el
  contenido de `intermedios/` — con tamaño y antigüedad. Click elige, doble
  click abre, y **click derecho** da Abrir, Mostrar en la carpeta, Copiar ruta,
  Renombrar y Borrar (con confirmación aparte, y aviso especial si el archivo
  es el `.map` fuente del proyecto).
- **Limpiar intermedios** borra `.p0`-`.p3`, `.lin`, `.pts`, `.wa_`, `.ext` y
  `.max` sin tocar el `.map`, el `.bsp` ni los logs.

Todo vive en `resdhlt-projects.json`, junto al ejecutable y separado de
`resdhlt-gui.json`, que sigue guardando las opciones sueltas de siempre.

### Actualizaciones

La GUI se actualiza sola desde las **releases** de
`github.com/metita/ReSDHLT`. Nunca desde los commits: mientras no publiques un
tag, nadie ve una actualización, por más que empujes cien veces a master.

- Comprueba **una vez por día** al abrir, en segundo plano. Se puede apagar
  desde el menú **Actualizaciones**, abajo a la derecha, que además tiene
  "Buscar ahora" y el link a las releases.
- Cuando hay una, aparece un aviso verde en la cabecera. Al abrirlo se ven la
  versión, el tamaño de la descarga y las notas de la release; nada se descarga
  hasta que pulses **Actualizar ahora**.
- Al aceptar: se baja el `.zip`, se comprueba que el tamaño coincida con lo que
  declara la release, se descomprime, y un script reemplaza el ejecutable y la
  carpeta `tools` cuando la GUI ya cerró (Windows no deja pisar un `.exe` en
  uso). Después la vuelve a abrir sola.
- **Tus proyectos y preferencias no se tocan**: `resdhlt-projects.json` y
  `resdhlt-gui.json` no están en el paquete. Si algo falla queda un
  `resdhlt-update.log` junto al ejecutable.

No hay dependencias nuevas para esto: usa el `curl.exe` que trae Windows 10+ y
el `serde_json` que ya estaba. Las descargas se aceptan sólo si la URL es de
`github.com`. **No hay verificación de firma**: la confianza es la misma que
tienes en tu cuenta de GitHub.

#### Publicar una versión

```powershell
# 1. sube la versión en gui/Cargo.toml (el workflow verifica que coincida)
# 2. commit y tag
git tag v0.2.0
git push origin v0.2.0
```

`.github/workflows/release.yml` compila las tools con CMake y la GUI con cargo,
corre los tests, arma `ReSDHLT-Windows-x64.zip` con la misma estructura de
siempre y publica la release. Si al paquete le falta algo esencial
(`resdhlt-gui.exe`, las cuatro tools o `sdhlt.wad`) el workflow falla en vez de
publicar algo roto.

### Interfaz

- **Arrastrar y soltar**: un `.map` va al campo de mapa; una carpeta va a
  herramientas, WADs o salida según lo que contenga.
- **WADs automáticos**: las rutas rotas de la lista del mapa se reubican por
  nombre de archivo. Ver más abajo.
- **Puntos de estado** verde/rojo en cada ruta: sabes si existe antes de
  compilar, y el botón Compilar solo se habilita cuando el `.map` y las
  herramientas son válidos.
- **Ventanas pequeñas**. La navegación se reduce a iconos o a un menú. Las columnas de opciones se recalculan con el ancho, y el contenido se
  centra con un ancho máximo para que no se estire en pantallas 4K.
- **Escala** con `A+` / `A-` (se guarda en el perfil), para monitores de alta
  densidad.
- **Idioma**: español o inglés. Por defecto sigue el idioma del sistema (un
  Windows en español abre en español; cualquier otro, en inglés) y el selector ES/EN permite cambiarlo. Se guarda con los proyectos. Ver
  [Idiomas](#idiomas).
- **Log** con filtro de texto, modo "solo problemas", contador de errores y
  avisos, y botones de copiar y guardar a archivo.
- **Barra de progreso** con el tiempo en vivo de la etapa en curso y el total.
- **Línea de comandos** exacta visible en Ajustes, para reproducir
  el compilado desde un script.

Las preferencias se guardan solas al cerrar la ventana y al empezar cada
compilación, en un `resdhlt-gui.json` junto al ejecutable. Si trabajas en varios
mapas, la pestaña **Proyectos** te evita reconfigurar cada vez.

### Probar en el juego

En la pestaña **Compilar**, la tarjeta "Probar en el juego" guarda la carpeta donde está `hl.exe` o
`cstrike.exe`. Con eso la GUI puede copiar el `.bsp` a `cstrike/maps` cada vez que una compilación
termina bien, abrir el juego directamente en el mapa, o las dos cosas. "Probar ahora" y "Solo copiar"
hacen lo mismo a mano con el último mapa compilado. Si el juego tiene ese mapa abierto, Windows no deja
reemplazarlo: hay que cambiar de mapa o cerrarlo.

La carpeta y los interruptores valen para todos los proyectos. "Avisar al terminar" hace parpadear el
botón de la barra de tareas cuando la compilación termina y la ventana no está al frente.

### Carpeta de salida

Si la dejas vacía, las herramientas escriben junto al `.map`: el `.bsp`, el
`.prt`, los logs y los intermedios `.p0`-`.p3` se mezclan con tus fuentes.

Si la indicas, el `.map` se copia ahí y se compila esa copia, así que todo lo
generado queda en esa carpeta. **El `.map` original nunca se modifica.**

Con **Carpeta por proyecto** (activado por defecto), esa carpeta no se llena de
archivos sueltos. Apuntando la salida a `Escritorio\Mapas`:

```
Escritorio\Mapas└── zm_hola\                     ← el nombre del proyecto
    ├── zm_hola.bsp              ← el resultado, solo
    └── intermedios        ├── zm_hola.log, .prt, .ext, .wa_, .p0-.p3, .lin, .pts
        ├── zm_hola.map           (la copia que se compiló)
        └── resdhlt-wads.cfg
```

El compilado corre dentro de `intermedios`, así que todo lo que ensucian las
herramientas queda ahí; al terminar bien, el `.bsp` se mueve un nivel arriba.
Puedes apuntar diez mapas a la misma carpeta de salida sin que se mezclen.

### Carpeta de WADs y "WADs automáticos"

Un `.map` guarda las rutas absolutas de los WADs de la máquina donde se hizo:

```
"wad" "/Program Files (x86)/Steam/.../valve/zhlt.wad;/Users/Admin/Documents/Mapping/Mapas/ar_azteca/ar_azteca.wad"
```

Esas rutas casi nunca sirven en otra PC. Peor todavía cuando no tienen letra de
unidad, como arriba: Windows las resuelve contra la unidad actual, así que un
mapa guardado en `E:` busca sus WADs en `E:\Users\...`. CSG entonces muere con
`Could not open wad file`.

**WADs automáticos** (activado por defecto) resuelve la lista antes de compilar:

1. Cada entrada de la clave `wad` se verifica. Las que existen se dejan como
   están.
2. Las rotas se buscan **por nombre de archivo** en la carpeta de WADs (hasta 3
   niveles de subcarpetas), junto al `.map` y en la carpeta de herramientas.
3. Siempre se agrega `sdhlt.wad`.
4. Si con eso siguen faltando texturas, se leen las que el mapa usa realmente
   (están en cada cara del `.map`) y se abre el directorio de cada `.wad` de tus
   carpetas para ver cuál las tiene. Se eligen los que aporten texturas que
   falten, del que más aporta al que menos, y se para en cuanto no falta
   ninguna. Un `.wad` que no aporta nada no se carga aunque esté al lado del
   mapa.
5. La lista se recorta a 500 entradas. CSG aborta con *"too many wad files"* al
   pasarse de `MAX_WADPATHS`, que este fork subió de 128 a 512 justamente
   porque 128 se alcanza sin querer con una biblioteca de texturas grande.
6. La lista se escribe en `resdhlt-wads.cfg` junto al mapa y se le pasa a CSG
   como `-wadcfgfile`, que hace que **ignore la clave del mapa**.

Sólo se leen la cabecera y el directorio de lumps de cada WAD, así que una
carpeta con mil WADs se revisa en menos de un segundo, y sólo cuando hace falta.

Tu `.map` no se modifica, no hace falta carpeta de salida, y lo que no aparezca
se avisa en el log en vez de matar el compilado.

A **RAD** la carpeta de WADs se le pasa aparte como `-waddir`.

## Los presets

| Preset | Para qué |
|---|---|
| **Borrador** | Ver si el mapa carga y no tiene leaks. VIS rápido, RAD rápido, 1 bounce. La luz y los FPS no son representativos. |
| **Recomendado** | El de todos los días, y el default al abrir. Calidad completa con las mejoras medidas de este fork. |
| **Publicar** | VIS completo, 12 rebotes, cielo 6, PCF 2, AO global 3, sombras de modelos, subdivisión por cuadrícula y caché incremental. |
| **Cine** | Sube a PCF 4, AO global 5 y 16 rebotes. Comprueba el resultado en el juego antes de publicar. |

El cálculo incremental guarda transferencias en `.inc` y oclusión ambiental de Vulkan en `.bsp.aocache` junto al mapa. Conserva la ruta de compilación para reutilizarlas. El cambio de color de una luz puede conservar ambas cachés. Los dos archivos son locales y se pueden regenerar. Desactiva «Caché incremental» para recalcular todo.

Para comparar contra la ruta de referencia, desactiva la GPU. Si solo quieres devolver la oclusión cercana a modelos a la CPU, inicia la interfaz con la variable de entorno `SDHLT_GPU_AO_MODELS=0`. Con `SDHLT_GPU_PCF=0` las sombras PCF fuerzan iluminación directa en CPU.

### Aceleración opcional de RAD

- **Caché de caras** y **Caché incremental** vienen activadas al abrir la GUI por primera vez y al elegir cualquier preset. Los proyectos guardados mantienen sus opciones. La caché de caras guarda iluminación filtrada, oclusión global y aportes de los parches en `.bsp.cpufacecache` para CPU y `.bsp.facecache` para Vulkan. Requiere un solo estilo y muestreo fijo. Busca “CPU face cache” o “Face cache” en el registro. La primera compilación todavía calcula la iluminación completa.
- **Caché de luces** requiere caché incremental e iluminación directa en Vulkan. Guarda la contribución directa por muestra en un archivo adicional .bsp.lightcache. En mapas de un solo estilo puede reutilizar parte del cálculo tras cambios de color o intensidad de luces puntuales y focos.
- **Sombras adaptativas** requiere PCF 2 o superior. Utiliza menos rayos para luces débiles y para direcciones del cielo con visibilidad uniforme. Al activarla, cambiar la energía de una luz invalida toda la caché directa.
- **Rebotes GPU** mantiene en Vulkan las transferencias compatibles. Si la escena requiere CPU, RAD vuelve a usarla.
- **Convergencia** puede detener el cálculo cuando el cambio máximo por canal de luz llega a 0,01. En la consola se puede elegir otro valor con -converge.

Las últimas tres opciones pueden modificar el resultado. Se guardan por proyecto. Para comparar, recompila con ellas desactivadas y sin caché.

## Qué trae de este fork

La pestaña **"Guía"** resume las reglas con los números medidos
detrás. Lo esencial:

- **Hilos en automático.** Este fork arregló dos bugs por los que las tools
  corrían monohilo (en Linux siempre; en Windows con CPUs de más de 32 hilos
  lógicos). Medido: 1.68× en una máquina de 2 núcleos.
- **`-skylevel 6` por defecto.** El loop de luz de cielo es el 96% de todos los
  rayos que lanza RAD. El nivel 6 usa 4× menos rayos que el 7 con una diferencia
  máxima de 1/255 por luxel. **RAD ~1.65× más rápido.**
- **VIS en `full` para publicar.** Es lo único que decide cuánto le pide el mapa
  al motor por frame.
- **`-subdivide` en 240.** No es conservador: es el techo de
  `MAX_SURFACE_EXTENT`. Subirlo hace que el mapa no cargue en software renderer
  ni en HLDS.
- **`-pre25` activado por defecto.** Baja el umbral de recorte de luz de 255 a
  188. Casi nadie usa el cliente del 25 aniversario, y el error es asimétrico:
  sin `-pre25` las zonas brillantes se rompen en clientes antiguos, mientras que
  al revés solo se ven un poco menos brillantes.
- **Texturas embebidas por defecto.** El jugador no necesita el WAD; a cambio el
  `.bsp` crece.

Los números están en `docs/BENCHMARKS.md`. Y lo que de verdad baja `wpoly` está en
`docs/FPS_Y_TOOL_TEXTURES.md`: el compilador ya hace casi todo lo que puede.

Opciones propias de este fork, todas con su explicación en la interfaz:

- **CSG, "Brushes deformados":** el arreglo de brushes no planos (vertex
  manipulation) y la diferencia mínima que lo dispara (`-noconvexfix`,
  `-convexgap`).
- **RAD, "Sombras y oclusión":** oclusión ambiental (`-ao` o `-aoall`, con
  alcance, intensidad, caída, rayos y color), sombras suaves (`-pcf`) y el
  freno a la luz que se filtra en las sombras (`-blurclamp`). Todo viene
  apagado; sin tocarlo, el mapa sale igual que antes.

## Análisis

La pestaña **"Análisis"** revisa un `.bsp` compilado sin Python ni scripts. Por
defecto corre sola después de cada compilación que termina bien:

- **Agujeros:** lanza rayos y marca donde el jugador vería a través de una
  pared. Si el `.map` del proyecto es el de ese `.bsp`, apunta a cada cara
  visible del `.map`.
- **wpoly por zona:** cuántas caras del mundo le manda el PVS al motor en cada
  zona, y cuáles son las peores.
- **Caras ocultas:** caras tapadas del todo por un `func_wall` fijo, y caras
  de entidades enterradas en paredes. Un `func_illusionary` no cuenta: no es
  sólido y un jugador puede meterse adentro. Con "Poner NULL en caras tapadas"
  (`-autonull`, pestaña CSG) el compilador quita solo las primeras.
- **Geometría:** caras no planas, no convexas o degeneradas.

Cada hallazgo trae su coordenada, con un botón para copiarla, y cada apartado se
puede guardar como pointfile (`.pts`) para abrirlo en J.A.C.K. o Hammer con
*Map > Load Pointfile*, igual que el rastro de un leak.

## Alcance

Hace cuatro cosas: configurar, compilar, mostrar el log en vivo con errores y
warnings resaltados, y analizar el mapa compilado. **No** copia el mapa al juego, no lo lanza, y no genera
`.res`. Fue una decisión deliberada para reducir la superficie de bugs en algo
que no puedo probar.

## Estructura

```
gui/
├── Cargo.toml
├── build.rs        compila assets/icon.rc con rc.exe del SDK y lo linkea
├── assets/
│   ├── make_icon.ps1   genera el .ico y el RGBA crudo (edita esto, no el .ico)
│   ├── resdhlt.ico     icono del .exe, 16 a 256 px
│   ├── icon_64.rgba    mismo icono ya decodificado, para la ventana
│   (el .rc con el icono y la versión lo genera build.rs)
├── lang/
│   └── en.json     traducción al inglés (clave = texto en español)
└── src/
    ├── main.rs      pestañas, layout y estado de la app
    ├── i18n.rs      idiomas: tr(), tf!, n_() y el test de cobertura
    ├── theme.rs     paleta y estilo de widgets (todo el color vive aquí)
    ├── widgets.rs   fila de opción, tarjeta, switch, chip, tab strip
    ├── projects.rs  proyectos guardados y vista de la carpeta
    ├── update.rs    releases de GitHub: comprobación e instalación
    ├── options.rs   opciones, descripciones, presets, línea de comandos
    ├── runner.rs    ejecuta las 4 etapas y streamea la salida
    └── analysis.rs  lector de .bsp y los análisis de la pestaña Análisis
```

Si quieres agregar un flag: va en `options.rs` (campo + a `*_args()`) y una fila
en la pestaña que corresponda en `main.rs`, usando `row` o `toggle_row`. Su
nombre y su descripción van envueltos en `tr()` y con su traducción en
`lang/en.json` (ver [Idiomas](#idiomas)).

## Idiomas

El español es el idioma fuente: los textos se escriben en español en el código y
ese mismo texto es la clave de las otras tablas, `lang/<código>.json`, que se
embeben en el ejecutable al compilar. Un texto sin traducción se muestra en
español, nunca vacío.

- `tr("Texto")` traduce un literal.
- `tf!("Copiado a {dst}", dst = ruta.display())` traduce una plantilla y
  después rellena sus `{nombre}`, así una traducción puede moverlos de lugar.
  Los formatos numéricos (`{:.1}`) se resuelven antes y entran como valor.
- `n_("Texto")` marca un literal que se guarda ahora y se traduce al mostrarse
  con `tr()`, como las etiquetas de una tabla `const`.

`cargo test` lee el código y falla si un texto marcado no está en alguna tabla,
si una tabla tiene textos que ya no existen o si los `{nombre}` de los dos lados
no coinciden. El CI lo corre en cada push.

Al cambiar un texto en español cambia su clave: actualiza la entrada de cada
tabla en el mismo commit.

Para agregar un idioma: copia `lang/en.json` a `lang/<código>.json`, traduce los
valores y agrega una línea a `LANGS` en `src/i18n.rs` con el código y el nombre
del idioma en ese idioma. El selector y la detección del sistema lo toman solos.

El estado del pie se colorea por sus palabras ("Listo", "guardado", "error",
"falló", "no pude", "Falta", "cancel"), así que las traducciones de los mensajes
de estado deben conservar esas palabras traducidas igual que en la tabla.

### Detalles que quizás no se ven

- Las etapas se ejecutan en un hilo aparte; la UI nunca se congela.
- El log se lee cortando en `\n` **y** en `\r`, porque las herramientas dibujan
  el progreso reescribiendo una línea con retornos de carro. Sin eso el log
  quedaría vacío hasta el final de cada etapa y después vomitaría todo junto.
- `stdout` y `stderr` se drenan en hilos separados: si solo leyeras uno, el otro
  puede llenar su buffer y bloquear al proceso hijo.
- En Windows se usa `CREATE_NO_WINDOW`, para que no aparezca una consola negra
  por cada etapa.
- Todas las filas de opción pasan por `widgets::row`, que reserva las mismas
  tres columnas (etiqueta, control, recomendación) con anchos calculados una vez
  por frame. Por eso los sliders y switches de las cinco pestañas caen sobre las
  mismas líneas verticales a cualquier tamaño de ventana.
- Los paneles de log lateral e inferior usan ids distintos: egui recuerda el
  tamaño de un panel por id, y compartirlo hacía que el log de abajo heredara el
  ancho del de la derecha como altura.
