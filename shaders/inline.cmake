# Writes OUT: IN with its #include "draw.glsl" line replaced by that file (uam's GLSL has no #include).
# cmake -DIN=<shader> -DINC=<draw.glsl> -DOUT=<file> -P inline.cmake
file(READ "${IN}" source)
file(READ "${INC}" include)
string(REPLACE "#include \"draw.glsl\"" "${include}" source "${source}")
file(WRITE "${OUT}" "${source}")
