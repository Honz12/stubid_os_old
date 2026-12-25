#pragma once
#include <stdint.h>
#include <stddef.h>
#include "libs/string.h"
#include "libs/types.h"
#include "libs/stdio.h"

#define MAX_ARG_COUNT 16
#define MAX_ARG_LEN 32

struct parsed_command {
	char argv[MAX_ARG_COUNT][MAX_ARG_LEN];
	int argc;
};

extern FILE *shell_log;

int run_command(char *command, FILE *out, FILE *err);
int init_shell(uint32_t max_command_count);

void demo_worker(void *arg);

