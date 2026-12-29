idf_component_register(SRCS "light.c" "power.c" "controls.c" "clock.c" "chime.c" "device.c" INCLUDE_DIRS "include")
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
