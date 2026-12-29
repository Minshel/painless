CC=		clang
CFLAGS=		-std=c11 -D_XOPEN_SOURCE=700 -O2 -Wall -Wextra -Wpedantic
LDFLAGS?=

BUILD_DIR=	build
TARGET=		painless
PSL_TARGET=	psl

COMMON_OBJS=	$(BUILD_DIR)/lexer.o \
		$(BUILD_DIR)/parser.o \
		$(BUILD_DIR)/exec.o \
		$(BUILD_DIR)/builtins.o \
		$(BUILD_DIR)/syntax.o \
		$(BUILD_DIR)/colorfuncs.o \
		$(BUILD_DIR)/psl_lexer.o \
		$(BUILD_DIR)/psl_parser.o \
		$(BUILD_DIR)/psl_eval.o \
		$(BUILD_DIR)/psl_sh.o

SHELL_OBJS=	$(BUILD_DIR)/main.o \
		$(BUILD_DIR)/line_edit.o \
		$(COMMON_OBJS)

PSL_OBJS=	$(BUILD_DIR)/psl_main.o \
		$(COMMON_OBJS)

PREFIX?=	/usr/local

.PHONY: all clean install uninstall

all: $(TARGET) $(PSL_TARGET)

$(TARGET): $(SHELL_OBJS)
	$(CC) $(CFLAGS) -o $@ $(SHELL_OBJS) $(LDFLAGS)

$(PSL_TARGET): $(PSL_OBJS)
	$(CC) $(CFLAGS) -o $@ $(PSL_OBJS) $(LDFLAGS)

$(BUILD_DIR)/main.o: src/main.c src/painless.h src/psl.h
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ src/main.c

$(BUILD_DIR)/line_edit.o: src/line_edit.c src/painless.h
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ src/line_edit.c

$(BUILD_DIR)/lexer.o: src/lexer.c src/painless.h
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ src/lexer.c

$(BUILD_DIR)/parser.o: src/parser.c src/painless.h
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ src/parser.c

$(BUILD_DIR)/exec.o: src/exec.c src/painless.h src/psl.h src/colorfuncs.h
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ src/exec.c

$(BUILD_DIR)/builtins.o: src/builtins.c src/painless.h src/psl.h src/colorfuncs.h
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ src/builtins.c

$(BUILD_DIR)/syntax.o: src/syntax.c src/syntax.h
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ src/syntax.c

$(BUILD_DIR)/colorfuncs.o: src/colorfuncs.c src/colorfuncs.h src/painless.h src/psl.h src/syntax.h
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ src/colorfuncs.c

$(BUILD_DIR)/psl_lexer.o: src/psl_lexer.c src/psl.h src/painless.h
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ src/psl_lexer.c

$(BUILD_DIR)/psl_parser.o: src/psl_parser.c src/psl.h src/painless.h
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ src/psl_parser.c

$(BUILD_DIR)/psl_eval.o: src/psl_eval.c src/psl.h src/painless.h src/colorfuncs.h
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ src/psl_eval.c

$(BUILD_DIR)/psl_sh.o: src/psl_sh.c src/psl.h src/painless.h
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ src/psl_sh.c

$(BUILD_DIR)/psl_main.o: src/psl_main.c src/psl.h src/painless.h
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) -c -o $@ src/psl_main.c

install: $(TARGET) $(PSL_TARGET)
	install -Dm755 $(TARGET) $(DESTDIR)$(PREFIX)/bin/$(TARGET)
	install -Dm755 $(PSL_TARGET) $(DESTDIR)$(PREFIX)/bin/$(PSL_TARGET)

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/$(TARGET) $(DESTDIR)$(PREFIX)/bin/$(PSL_TARGET)

clean:
	rm -rf $(BUILD_DIR) $(TARGET) $(PSL_TARGET)
