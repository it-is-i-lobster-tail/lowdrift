idf_component_register(SRCS "control.c" "transfer.c" INCLUDE_DIRS "include" REQUIRES core sound)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
