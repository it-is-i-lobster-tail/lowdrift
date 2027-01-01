CFLAGS = -std=gnu11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -I../components/core/include -I../components/sound/include
SOUND = $(wildcard ../components/sound/*.c)
HEADERS = $(wildcard ../components/*/include/*.h ../components/sound/*.inc *.inc)
run: core_test sound_test
	./core_test
	./sound_test
core_test: test.c $(wildcard ../components/core/*.c) $(SOUND) $(HEADERS)
	$(CC) $(CFLAGS) test.c $(wildcard ../components/core/*.c) $(SOUND) -lm -o $@
sound_test: test_sound.c $(SOUND) $(HEADERS)
	$(CC) $(CFLAGS) -O2 test_sound.c $(SOUND) -lm -o $@
clean:
	rm -f core_test sound_test
