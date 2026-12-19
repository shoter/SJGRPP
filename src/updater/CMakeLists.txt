# The part of the updater program that the unit tests cover is built into the game library for them.
# The program itself (updater_main.cpp) is a target of its own, see the CMakeLists.txt in the root.
add_files(
    update_package.cpp
    update_package.h
    CONDITION ZLIB_FOUND
)

add_files(
    updater_text.cpp
    updater_text.h
)
