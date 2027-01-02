idf_component_register(SRCS "renderer.c" "aac.c" "player.c" "mixer.c" INCLUDE_DIRS "include")
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror -O2)
