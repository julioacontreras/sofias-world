# Install rules for a playable package of the game (cmake --install build/Release --prefix <dir>).
#
# macOS: <prefix>/Sofia's World.app
#   Contents/MacOS/sofias-world          the engine runtime
#   Contents/Resources/{shaders,fonts,game,SofiasWorld.icns,LICENSE,THIRD_PARTY_NOTICES.md}
#   (SDL_GetBasePath, so fs::executable_directory(), is Contents/Resources inside a bundle.)
# Linux: <prefix>/SofiasWorld
#   sofias-world                          launcher script
#   bin/engine and bin/{shaders,fonts,game}, LICENSE, THIRD_PARTY_NOTICES.md
#
# engine/main.cpp runs <executable_directory>/game when no folder is given, and game/main.json's
# "saves": "user" keeps the saves in the user's data folder. tools/packaging/ turns the install
# into the .dmg / .tar.gz that a release ships.

set(SW_APP_NAME "Sofia's World")
set(SW_VERSION "${PROJECT_VERSION}" CACHE STRING "Version shown in the package (the release tag)")

if(APPLE)
    set(_bundle "${SW_APP_NAME}.app/Contents")
    set(_bin "${_bundle}/MacOS")
    set(_res "${_bundle}/Resources")
    install(PROGRAMS "$<TARGET_FILE:engine_runtime>" DESTINATION "${_bin}" RENAME sofias-world)
    configure_file("${PROJECT_SOURCE_DIR}/tools/packaging/Info.plist.in"
                   "${PROJECT_BINARY_DIR}/packaging/Info.plist" @ONLY)
    install(FILES "${PROJECT_BINARY_DIR}/packaging/Info.plist" DESTINATION "${_bundle}")
    install(FILES "${PROJECT_SOURCE_DIR}/tools/packaging/SofiasWorld.icns" DESTINATION "${_res}" OPTIONAL)
else()
    set(_res "SofiasWorld/bin")
    install(PROGRAMS "$<TARGET_FILE:engine_runtime>" DESTINATION "${_res}")
    install(PROGRAMS "${PROJECT_SOURCE_DIR}/tools/packaging/sofias-world.sh" DESTINATION SofiasWorld
            RENAME sofias-world)
endif()

# Compiled shaders (not the Debug hot-reload outputs) and the built-in UI fonts.
install(DIRECTORY "${PROJECT_BINARY_DIR}/engine/shaders/" DESTINATION "${_res}/shaders"
        PATTERN "hot_reload" EXCLUDE)
install(DIRECTORY "${PROJECT_SOURCE_DIR}/engine/editor/fonts/" DESTINATION "${_res}/fonts")

# The game, without its asset generators, development saves and caches.
install(DIRECTORY "${PROJECT_SOURCE_DIR}/game/" DESTINATION "${_res}/game"
        PATTERN "tools" EXCLUDE
        PATTERN "saves" EXCLUDE
        PATTERN "baked" EXCLUDE
        PATTERN "__pycache__" EXCLUDE
        PATTERN "CLAUDE.md" EXCLUDE
        PATTERN "SOUNDS.md" EXCLUDE
        PATTERN ".gitignore" EXCLUDE
        PATTERN ".DS_Store" EXCLUDE)

if(APPLE)
    set(_docs "${_res}")
else()
    set(_docs SofiasWorld)
endif()
install(FILES "${PROJECT_SOURCE_DIR}/LICENSE" "${PROJECT_SOURCE_DIR}/THIRD_PARTY_NOTICES.md" DESTINATION "${_docs}")
