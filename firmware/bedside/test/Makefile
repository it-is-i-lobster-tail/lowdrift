CFLAGS = -std=gnu11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -I../components/core/include -I../components/sound/include -I../components/link/include
SOUND = $(wildcard ../components/sound/*.c)
HEADERS = $(wildcard ../components/*/include/*.h ../components/sound/*.inc *.inc)
run: core_test sound_test link_test
	./core_test
	./link_test
	./sound_test
core_test: test.c $(wildcard ../components/core/*.c) $(SOUND) $(HEADERS)
	$(CC) $(CFLAGS) test.c $(wildcard ../components/core/*.c) $(SOUND) -lm -o $@
sound_test: test_sound.c $(SOUND) $(HEADERS)
	$(CC) $(CFLAGS) -O2 test_sound.c $(SOUND) -lm -o $@
link_test: test_link.c $(wildcard ../components/link/*.c ../components/core/*.c) $(SOUND) $(HEADERS)
	$(CC) $(CFLAGS) -Wl,--wrap=rename,--wrap=remove,--wrap=fsync test_link.c $(wildcard ../components/link/*.c ../components/core/*.c) $(SOUND) -lm -o $@
link_host: link_host.c $(wildcard ../components/link/*.c ../components/core/*.c) $(SOUND) $(HEADERS)
	$(CC) $(CFLAGS) link_host.c $(wildcard ../components/link/*.c ../components/core/*.c) $(SOUND) -lm -o $@
clean:
	rm -f core_test sound_test link_test link_host
