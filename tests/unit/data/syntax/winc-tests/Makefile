all: $(OUT) build
	$(CC) -o $@ $^ $(SRC:.c=.o) $$HOME
FILES := $(shell ls)
ifeq ($(OS),Darwin)
%.o: %.c
