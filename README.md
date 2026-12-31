# Sofia's World

Un juego de plataformas en 2,5D dentro del sueño de una niña. Sofia se duerme en su cuarto y despierta en un
mundo de juguete: un camino de colchas y puentes, un puzle de letras que abre una puerta, un oso de peluche
gigante al que subirse, y un castillo con fuegos artificiales al final.

![El menú de Sofia's World](.github/media/menu.jpg)

Se juega con el **teclado**, con un **mando**, con el **cuerpo** delante de la cámara o con la **voz**.

![El mundo del sueño](.github/media/level.jpg)

## Jugar

Todavía no hay una versión publicada: de momento se juega [desde el código](#compilar-desde-el-código).
Cuando la haya, estará en **[Releases](../../releases)**.

- **macOS** (Apple silicon, macOS 14 o posterior): abre el `.dmg` y arrastra la app a **Aplicaciones**. No está
  firmada por Apple: la primera vez, ve a **Ajustes del Sistema → Privacidad y seguridad** y pulsa **Abrir
  igualmente**.
- **Linux** (x86_64): descomprime el `.tar.gz` y ejecuta `SofiasWorld/sofias-world`. Necesita una gráfica con
  Vulkan. La cámara solo funciona en macOS.
- **Windows**: todavía no.

## Controles

| Acción | Teclado | Mando | Cámara (macOS) |
|---|---|---|---|
| Caminar | ← → | Stick izquierdo o cruceta | Inclinarse |
| Correr | Q | Gatillo o botón superior izquierdo | Inclinarse más |
| Saltar | ↑ o Espacio | Botón de abajo | Saltar |
| Usar: cajas, palanca, oso | W | Botón de la izquierda | Una mano por encima de la cabeza |
| Volver a jugar, en la meta | Intro | Start | Las dos manos arriba un segundo |
| Cambiar de forma de jugar | C | | |
| Salir | Escape | | |

- **Cámara**: ponte donde se te vea de la cabeza a la cadera y quédate quieto un momento. En el menú, la rueda de
  abajo a la izquierda permite grabar tus propias poses.
- **Voz**: la primera vez grabas una palabra para cada acción, tres veces, en el idioma que quieras. Sofia sigue
  andando hasta que dices otra. Elige palabras que suenen distintas, y una corta para saltar.
- **Sonido**: empieza apagado; se enciende en la rueda del menú.

### Privacidad

La cámara y el micrófono solo se abren si eliges jugar con ellos. Todo ocurre en tu ordenador: ni las imágenes ni
el sonido se guardan ni se envían. Solo se guardan los números de tus poses y palabras, junto a los ajustes:

- macOS: `~/Library/Application Support/Sofia's World/saves`
- Linux: `~/.local/share/Sofia's World/saves`

## Compilar desde el código

Requisitos: CMake 3.25+, Ninja, Conan 2, Python 3, un compilador C++20 (Xcode 16+ en macOS, GCC 13+ en Linux) y, en
Linux, `libvulkan-dev`.

```sh
conan profile detect                                # una vez
conan install . -s build_type=Release -s compiler.cppstd=20 --build=missing
cmake --preset release -DENGINE_ENABLE_VULKAN=OFF   # en macOS; en Linux, sin esa opción
cmake --build --preset release
python3 -I tools/generate_sounds.py                 # sonidos provisionales (ver game/SOUNDS.md)
ctest --preset release
./build/Release/engine/engine game                  # jugar
```

Paquete descargable:

```sh
tools/packaging/package.sh build/Release 0.1.0 dist
tools/packaging/smoke_test.sh dist/SofiasWorld-0.1.0-* /tmp/shot.png
```

Para publicar una versión, empuja una etiqueta `vX.Y.Z`: `.github/workflows/release.yml` compila en macOS y Linux,
pasa los tests, prueba los paquetes y crea la Release.

## Estructura

- `game/`: el juego: escenas JSON, scripts Lua, modelos y efectos. Ver [`game/CLAUDE.md`](game/CLAUDE.md).
- `engine/`: el motor 3D (C++20; Metal en macOS, Vulkan en Linux), copiado de
  [engine3D](https://github.com/julioacontreras/engine3D).
- `tests/`: los tests (`ctest`).
- `tools/`: sonidos provisionales y paquetes.

## Licencia

Código bajo licencia MIT ([`LICENSE`](LICENSE)). Dependencias y recursos de terceros en
[`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).
