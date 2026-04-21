CFLAGS = -std=c11 -g -O0 -Wall -Wno-switch
SRCS = $(wildcard src/*.c)
OBJS = $(SRCS:.c=.o)

aicc: $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS)

$(OBJS): $(wildcard src/*.h)

test: aicc
	./test/test.sh

clean:
	rm -f aicc src/*.o tmp*

.PHONY: test clean
