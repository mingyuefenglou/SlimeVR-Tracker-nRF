CC ?= cc
CFLAGS ?= -O2 -std=c11 -Wall -Wextra -Werror -I../../../src/connection
DEPS = Makefile test_follow.c ../../../src/connection/nini_follow.h ../../../src/connection/nini_follow.c
BINS = test_follow
.PHONY: check clean
check: $(BINS)
	@set -e; for test in $(BINS); do ./$$test; done
test_follow: $(DEPS)
	$(CC) $(CFLAGS) -I. -o $@ test_follow.c ../../../src/connection/nini_follow.c
clean:
	$(RM) $(BINS)
