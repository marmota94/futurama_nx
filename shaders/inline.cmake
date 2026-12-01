# Writes OUT: IN with its #include "draw.glsl" line replaced by that file (uam's GLSL has no #include), and with
# DEFINES (when given: NAME or NAME=VALUE, separated by commas) defined after its #version line (uam has no -D: a
# program's variants).
# cmake -DIN=<shader> -DINC=<draw.glsl> -DOUT=<file> [-DDEFINES=EARLY_Z,MODE=10] -P inline.cmake
file(READ "${IN}" source)
file(READ "${INC}" include)
string(REPLACE "#include \"draw.glsl\"" "${include}" source "${source}")
if(DEFINES)
    set(lines "")
    string(REPLACE "," ";" defines "${DEFINES}")
    foreach(d IN LISTS defines)
        string(REPLACE "=" " " d "${d}")
        string(APPEND lines "#define ${d}\n")
    endforeach()
    string(REGEX REPLACE "#version 460\r?\n" "#version 460\n${lines}" source "${source}")
endif()
file(WRITE "${OUT}" "${source}")
