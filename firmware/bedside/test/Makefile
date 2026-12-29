CFLAGS = -std=gnu11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -I../components/core/include
run: core_test
	./core_test
core_test: test.c $(wildcard ../components/core/*.c) ../components/core/include/core.h
	$(CC) $(CFLAGS) test.c $(wildcard ../components/core/*.c) -lm -o $@
clean:
	rm -f core_test
