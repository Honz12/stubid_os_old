#include "shell.h"
#include "hardware/block.h"
#include "hardware/kalloc.h"
#include "hardware/qemu.h"
#include "display/term.h"
#include "drivers/fs/fat32.h"

typedef int (*command_fn)(
	int argc, char **argv,
	FILE *stdout,
	FILE *stderr
);

#define COMMAND_FN_DEF(name) static int cmd_##name(int argc, char **argv, FILE *stdout, FILE *stderr)

struct command_map {
	/*
	 * In this structure are two counters
	 * `commandc` counts the already occupied command identifiers
	 * `total_space` counts the max capacity of the allocated buffers
	 */
	uint32_t commandc;
	uint32_t total_space;
	char (*indentifiers)[MAX_ARG_LEN];

	command_fn *entry_points;
};

struct block_dev *selected_disk = NULL;

FILE *shell_log = NULL;
static struct command_map command_map;

int parse_command(char *command, struct parsed_command *out, struct io_stream *err) {
	out->argc = 0;
	int caret = 0;
	bool string_open = false;
	while (*command) {
		if (out->argc < MAX_ARG_COUNT) {
			if (*command == ' ' && !string_open) {
				if (caret) {
					out->argv[out->argc][caret] = 0;
					out->argc++;
					caret = 0;
				}
			} else {
				if (caret < MAX_ARG_LEN - 1) {
					if (*command == '"') {
						string_open = !string_open;
					}
					else {
						out->argv[out->argc][caret] = *command;
						caret++;
					}
				}
				else {
					fprintf(err, "Failed to parse command: Argument is larger than %d characters.\n", MAX_ARG_LEN);
					return 1;
				}
			}
		}
		else {
			fprintf(err, "Failed to parse command: Lenghts exceeds %d arguments.\n", MAX_ARG_COUNT);
			return 1;
		}
		command++;
	}
	if (caret != 0) {
		out->argv[out->argc][caret] = 0;
		out->argc++;
	}
	return 0;
}

static command_fn find_command_fn(const char *iden, struct command_map *cmap) {
	fprintf(shell_log, "FIND_COMMAND_FN(\"%s\", %p)\n", iden, cmap);

	fprintf(shell_log, "\tCMAP->COMMANDC = %d\n", cmap->commandc);
	for (int i = 0; i < cmap->commandc; i++) {
		if (strcmp(cmap->indentifiers[i], iden) == 0) {
			command_fn entry = cmap->entry_points[i];

			return entry;
		}
	}
	return NULL;
}

int exec_command(
	struct parsed_command *cmd, struct command_map *cmap,
	FILE *out, FILE *err
) {
	if (cmd->argc == 0) return 0;
	char *command = cmd->argv[0];

	char *call_argv[MAX_ARG_COUNT];
	for (int i = 0; i < cmd->argc; i++) {
		call_argv[i] = cmd->argv[i];
	}

	command_fn entry = find_command_fn(command, cmap);
	fprintf(shell_log, "ENTRY FUNCTION POINTER: %p\n", entry);
	if (entry == NULL) {
		fprintf(err, "Failed to execute command: Unknown command '%s'.\n", command);
		return 1;
	}
	return entry(cmd->argc, call_argv, out, err);
}

COMMAND_FN_DEF(dsel) {
	if (argc == 2) {
		const char *dev_name = argv[1];
		selected_disk = block_get_disk(dev_name);
		if (selected_disk) {
			fprintf(stdout, "Selected disk device '%s' (%p)\n", dev_name, selected_disk);
			return 0;
		}
		else {
			fprintf(
				stderr,
				"Failed to select disk device '%s', no disk devices have that identifier.\n",
				dev_name
			);
		}
		return 1;
	}
	fprintf(stderr, "Expected one argument.\n");
	return 1;
}

COMMAND_FN_DEF(dinfo) {
	if (!selected_disk) {
		fputs(stderr, "No disk device selected use `dsel <id>` to select one.\n");
		return 1;
	}

	fprintf(stdout, "INFO OF VOLUME '%s':\n", selected_disk->name);
	fprintf(stdout, "Volume type: %s\n", block_dev_type_names[selected_disk->type]);
	fprintf(stdout, "Sector size: %d bytes\n", selected_disk->sector_size);
	fprintf(stdout, "Present?: %s\n", selected_disk->present ? "true" : "false");
	return 0;
}

COMMAND_FN_DEF(dlist) {
	fprintf(stdout,
		"+----------+-------------+\n"
		"| NAME     | SECTOR SIZE |\n"
		"+----------+-------------+\n");
	for (int i = 0; i < MAX_DISK_DEVICES; i++) {
		if (disk_devices[i]) {
			fprintf(
				stdout,
				"| %8s | %5d bytes |\n",
				disk_devices[i]->name,
				disk_devices[i]->sector_size
			);
		}
	}
	fprintf(stdout, "+----------+-------------+\n");
	return 0;
}

COMMAND_FN_DEF(dread) {
	if (!selected_disk) {
		fputs(stderr, "No disk device selected use `dsel <id>` to select one.\n");
		return 1;
	}
	
	if (!selected_disk->present) {
		fputs(stderr, "The disk device is not present (initialized).\n");
		return 1;
	}
	
	if (argc == 2) {
		uint64_t lba;
		str_to_uint_dec(argv[1], &lba);

		//fprintf(stdout, "LBA: %d\n", lba);

		size_t buffer_size = selected_disk->sector_size;
		void *buffer = kalloc(buffer_size);

		if (!buffer) {
			fprintf(stderr, "Failed to allocate %d bytes of buffer for sector read.\n", buffer_size);
			return 1;
		}

		//fprintf(stdout, "Buffer - pointer: %p, size: %d bytes\n", buffer, buffer_size);

		read_sector(selected_disk, lba, buffer);
		dump_mem(buffer, buffer_size, 16, stdout);

		kfree(buffer);

		return 0;
	}

	fputs(stderr, "Expected one argument.\n");
	return 1;
}

COMMAND_FN_DEF(dformat) {
	if (!selected_disk) {
		fputs(stderr, "No disk device selected use `dsel <id>` to select one.\n");
		return 1;
	}
	
	if (!selected_disk->present) {
		fputs(stderr, "The disk device is not present (initialized).\n");
		return 1;
	}

	return fat32_format_disk(selected_disk, 0x40000, "STUBIDOS");
}

COMMAND_FN_DEF(shutdown) {
	qemu_shutdown();
	return 1;
}

COMMAND_FN_DEF(reboot) {
	qemu_reboot();
	return 1;
}

COMMAND_FN_DEF(clear) {
	term_clear(stdout);
	stdout->flush(stdout);
	return 0;
}

COMMAND_FN_DEF(help) {
	for (int i = 0; i < command_map.commandc; i++) {
		fprintf(shell_log, "%d\n", i);
		fprintf(stdout, "%s\n", command_map.indentifiers[i]);
	}
	return 0;
}

COMMAND_FN_DEF(loop) {
	// syntax: `loop <times> <command...>`
	if (argc >= 3) {
		uint64_t loop_count;
		if (str_to_uint_dec(argv[1], &loop_count)) return 1;
		struct parsed_command rc;
		for (int i = 2; i < argc; i++) {
			for (int j = 0; j < MAX_ARG_LEN; j++) {
				rc.argv[i - 2][j] = argv[i][j];
			}
		}
		rc.argc = argc - 2;
		while (loop_count) {
			exec_command(&rc, &command_map, stdout, stderr);
			loop_count--;
		}
		return 0;
	}
	fputs(stderr, "Too few arguments, expected at least three.");
	return 1;
}

COMMAND_FN_DEF(echo) {
	for (int i = 1; i < argc; i++) {
		fputs(stdout, argv[i]);
	}
	fputc(stdout, '\n');
	return 0;
}

int add_command(char *iden, command_fn entry_point, struct command_map *cmap) {
	fprintf(shell_log, "ADD_COMMAND(\"%s\", %p, %p)\n", iden, entry_point, cmap);
	if (find_command_fn(iden, cmap) != NULL) {
		return 1;
	}

	if (cmap->commandc >= cmap->total_space) {
		return 2;
	}

	for (int i = 0; i < MAX_ARG_COUNT && *iden; i++) {
		cmap->indentifiers[cmap->commandc][i] = *iden;
		iden++;
	}
	cmap->entry_points[cmap->commandc] = entry_point;
	cmap->commandc++;
	return 0;
}

int init_shell(uint32_t max_command_count) {
	fprintf(shell_log, "INIT_SHELL(%u)\n", max_command_count);
	command_map.commandc = 0;
	command_map.total_space = max_command_count;
	command_map.indentifiers = kalloc(max_command_count * sizeof(command_map.indentifiers[0]));
	if (command_map.indentifiers == NULL) {
		return 1;
	}
	command_map.entry_points = kalloc(max_command_count * sizeof(command_map.entry_points[0]));
	if (command_map.entry_points == NULL) {
		return 1;
	}

	add_command("dsel", &cmd_dsel, &command_map);
	add_command("dinfo", &cmd_dinfo, &command_map);
	add_command("dlist", &cmd_dlist, &command_map);
	add_command("dread", &cmd_dread, &command_map);
	add_command("dformat", &cmd_dformat, &command_map);

	add_command("shutdown", &cmd_shutdown, &command_map);
	add_command("reboot", &cmd_reboot, &command_map);

	add_command("clear", &cmd_clear, &command_map);
	add_command("help", &cmd_help, &command_map);
	add_command("loop", &cmd_loop, &command_map);
	add_command("echo", &cmd_echo, &command_map);

	return 0;
}

int run_command(char *command, FILE *out, FILE *err) {
	//fprintf(log, "Running command '%s'...\n", command);
	struct parsed_command parsed;
	int rcode;

	rcode = parse_command(command, &parsed, err);
	if (rcode) {
		fprintf(err, "Got error code %d (from parser).\n", rcode);
		return rcode;
	}

	rcode = exec_command(&parsed, &command_map, out, err);
	if (rcode) {
		fprintf(err, "Got error code %d (from exec).\n", rcode);
		return rcode;
	}

	return 0;
}

