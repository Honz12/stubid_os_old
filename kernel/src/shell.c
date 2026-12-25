#include "shell.h"
#include "hardware/block.h"
#include "hardware/kalloc.h"
#include "hardware/qemu.h"
#include "display/term.h"
#include "drivers/fs/fat32.h"
#include "install.h"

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

#define PC_WRITE(value) out->argv[out->argc][caret] = (value)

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
					else if (*command == '\\') {
						command++;
						switch (*command) {
							case 'n':
								PC_WRITE('\n');
								break;
							case 't':
								PC_WRITE('\t');
								break;
							case 'b':
								PC_WRITE('\b');
								break;
							case 'a':
								PC_WRITE('\a');
								break;
							case '0':
								PC_WRITE('\0');
								break;
							case 'e':
								PC_WRITE('\x1b');
								break;
							case '"':
								PC_WRITE('"');
								break;
							case '\'':
								PC_WRITE('\'');
								break;
							default:
								PC_WRITE(*command);
								break;
						}
						command++;
					}
					else {
						PC_WRITE(*command);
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
			fat32_mount(selected_disk);
			// If the disk has a FAT32 volume, show its label;
			// otherwise show the device id (e.g., "disk0").
			char label[12];
			const char *display = selected_disk->name;
			if (fat32_volume_label(selected_disk, label, sizeof(label)) == 0 && label[0]) {
				// replace the device name field with the FS label
				int i = 0;
				while (label[i] && i < (int)sizeof(selected_disk->name) - 1) {
					selected_disk->name[i] = label[i];
					i++;
				}
				selected_disk->name[i] = '\0';
				display = selected_disk->name;
			} else if (selected_disk->id) {
				display = selected_disk->id;
			}
			fprintf(stdout, "Selected disk device '%s' (%p)\n", display, selected_disk);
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

	fprintf(stdout, "INFO OF VOLUME '%s' (id=%s):\n", selected_disk->name,
	        selected_disk->id ? selected_disk->id : "?");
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
				disk_devices[i]->name[0] ? disk_devices[i]->name : (disk_devices[i]->id ? disk_devices[i]->id : "?"),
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
		if (str_to_uint_dec(argv[1], &lba) != 0) {
			fprintf(stderr, "Invalid LBA '%s'.\n", argv[1]);
			return 1;
		}

		size_t buffer_size = selected_disk->sector_size;
		void *buffer = kalloc(buffer_size);

		if (!buffer) {
			fprintf(stderr, "Failed to allocate %d bytes of buffer for sector read.\n", buffer_size);
			return 1;
		}

		if (read_sector(selected_disk, lba, buffer) != 0) {
			kfree(buffer);
			fprintf(stderr, "Failed to read sector %d.\n", lba);
			return 1;
		}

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

	uint32_t sectors = selected_disk->total_sectors ? selected_disk->total_sectors : 0x40000;
	int rc = fat32_format_disk(selected_disk, sectors, "STUBIDOS");
	if (rc == 0) {
		fat32_mount(selected_disk);
	}
	return rc;
}

COMMAND_FN_DEF(ls) {
	const char *path = argc >= 2 ? argv[1] : "/";
	return list_dir(path, stdout);
}

COMMAND_FN_DEF(fcat) {
	if (argc != 2) {
		fputs(stderr, "Expected one argument: fcat <path>\n");
		return 1;
	}
	FILE *f = fat32_fopen(argv[1]);
	if (!f) {
		fprintf(stderr, "Failed to open '%s'.\n", argv[1]);
		return 1;
	}
	char buf[512];
	size_t n;
	while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
		fwrite(buf, 1, n, stdout);
	}
	fat32_fclose(f);
	return 0;
}

COMMAND_FN_DEF(fwrite) {
	if (argc != 3) {
		fputs(stderr, "Expected two arguments: fwrite <path> <text>\n");
		return 1;
	}
	FILE *f = fat32_fopen(argv[1]);
	if (!f) {
		fprintf(stderr, "Failed to open '%s'.\n", argv[1]);
		return 1;
	}
	size_t len = strlen(argv[2]);
	size_t written = fwrite(argv[2], 1, len, f);
	fat32_fclose(f);
	return written == len ? 0 : 1;
}

COMMAND_FN_DEF(rm) {
	if (argc != 2) {
		fputs(stderr, "Expected one argument: rm <path>\n");
		return 1;
	}
	if (fat32_remove(argv[1]) != 0) {
		fprintf(stderr, "Failed to remove '%s'.\n", argv[1]);
		return 1;
	}
	return 0;
}

COMMAND_FN_DEF(rmdir) {
	if (argc != 2) {
		fputs(stderr, "Expected one argument: rmdir <path>\n");
		return 1;
	}
	if (fat32_remove_dir(argv[1]) != 0) {
		fprintf(stderr, "Failed to remove directory '%s'.\n", argv[1]);
		return 1;
	}
	return 0;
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

COMMAND_FN_DEF(install) {
	if (argc != 1) {
		fputs(stderr, "Expected no arguments: install\n");
		return 1;
	}

	return install_os(stdout, stderr, selected_disk);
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
	add_command("install", &cmd_install, &command_map);
	add_command("ls", &cmd_ls, &command_map);
	add_command("fcat", &cmd_fcat, &command_map);
	add_command("fwrite", &cmd_fwrite, &command_map);
	add_command("rm", &cmd_rm, &command_map);
	add_command("rmdir", &cmd_rmdir, &command_map);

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

