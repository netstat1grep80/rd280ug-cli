CC = clang
CFLAGS = -Wall -Wextra -Werror -O2
LDFLAGS = -framework IOKit -framework CoreFoundation

moonhalo: moonhalo.c
	$(CC) $(CFLAGS) -o $@ moonhalo.c $(LDFLAGS)

clean:
	rm -f moonhalo
