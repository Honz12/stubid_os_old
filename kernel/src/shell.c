#include "shell.h"
#include "hardware/block.h"
#include "hardware/kalloc.h"
#include "hardware/qemu.h"
#include "hardware/sched.h"
#include "display/term.h"
#include "drivers/fs/fat32.h"
#include "install.h"
#include "exec/elf.h"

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

static int resolve_elf_path(const char *name, int argc, char *const argv[], elf_image_t *img, const char **used_out) {
	if (!name || !name[0]) return -1;
	char path[128];
	char path2[128];
	const char *candidates[4];
	int n = 0;
	candidates[n++] = name;
	if (name[0] != '/') {
		size_t i = 0;
		path[0] = '/';
		while (name[i] && i + 2 < sizeof(path)) { path[i + 1] = name[i]; i++; }
		path[i + 1] = '\0';
		candidates[n++] = path;
		const char *prefix = "/preinstalled/";
		size_t j = 0; while (prefix[j] && j + 1 < sizeof(path2)) { path2[j] = prefix[j]; j++; }
		i = 0; while (name[i] && j + 1 < sizeof(path2)) { path2[j++] = name[i++]; }
		path2[j] = '\0';
		candidates[n++] = path2;
	}
	int saw_notfound = 0;
	for (int i = 0; i < n; i++) {
		int rc = elf_load_path(candidates[i], argc, argv, img);
		if (rc == 0) { if (used_out) *used_out = candidates[i]; return 0; }
		if (rc == -2) saw_notfound = 1;
		else return rc;
	}
	return saw_notfound ? -1 : -2;
}

static int try_exec_program(struct parsed_command *cmd, FILE *out, FILE *err) {
	elf_image_t img;
	const char *used = NULL;
	char *argv_ptrs[MAX_ARG_COUNT];
	for (int i = 0; i < cmd->argc; i++) argv_ptrs[i] = cmd->argv[i];
	int rc = resolve_elf_path(cmd->argv[0], cmd->argc, argv_ptrs, &img, &used);
	if (rc == -1) return -1;
	if (rc != 0) {
		fprintf(err, "exec: failed to load '%s' (err=%d)\n", cmd->argv[0], rc);
		return -2;
	}

	uint64_t pid = sched_create_user(used, img.pml4_phys, img.entry, img.user_stack_top,
	                                 img.image_base, img.image_size);
	if (pid == 0) {
		fprintf(err, "exec: failed to create process for '%s'\n", used);
		return -2;
	}

	int exit_code = 0;
	sched_set_fg_pid(pid);
	if (sched_wait(pid, &exit_code) != 0) {
		sched_set_fg_pid(0);
		fprintf(err, "exec: wait failed for '%s'\n", used);
		return -2;
	}
	sched_set_fg_pid(0);
	fprintf(out, "[exit %d]\n", exit_code);
	return exit_code;
}

struct spawn_job {
	command_fn fn;
	int argc;
	char **argv;
	FILE *out;
	FILE *err;
	char name[PROC_NAME_LEN];
};

static void spawn_job_trampoline(void *arg) {
	struct spawn_job *job = (struct spawn_job *)arg;
	int code = 1;
	if (job && job->fn) {
		code = job->fn(job->argc, job->argv, job->out, job->err);
	}
	// free argv strings
	if (job) {
		for (int i = 0; i < job->argc; i++) {
			if (job->argv && job->argv[i]) kfree(job->argv[i]);
		}
		if (job->argv) kfree(job->argv);
		kfree(job);
	}
	sched_set_exit_code(code);
	sched_exit();
}

static uint64_t spawn_builtin_command(struct parsed_command *cmd, FILE *out, FILE *err) {
	command_fn fn = find_command_fn(cmd->argv[0], &command_map);
	if (!fn) return 0;

	struct spawn_job *job = (struct spawn_job *)kalloc(sizeof(struct spawn_job));
	if (!job) return 0;
	for (size_t zi = 0; zi < sizeof(*job); zi++) ((uint8_t*)job)[zi] = 0;
	job->fn = fn;
	job->argc = cmd->argc;
	job->out = out;
	job->err = err;
	job->argv = (char **)kalloc(sizeof(char *) * (cmd->argc + 1));
	if (!job->argv) { kfree(job); return 0; }
	for (int i = 0; i < cmd->argc; i++) {
		size_t len = strlen(cmd->argv[i]);
		job->argv[i] = (char *)kalloc(len + 1);
		if (!job->argv[i]) {
			for (int j = 0; j < i; j++) kfree(job->argv[j]);
			kfree(job->argv);
			kfree(job);
			return 0;
		}
		memcpy(job->argv[i], cmd->argv[i], len + 1);
	}
	job->argv[cmd->argc] = NULL;

	// name
	size_t i = 0; while (cmd->argv[0][i] && i + 1 < PROC_NAME_LEN) { job->name[i] = cmd->argv[0][i]; i++; } job->name[i] = 0;

	uint64_t pid = sched_create(job->name, &spawn_job_trampoline, job);
	if (pid == 0) {
		for (int i = 0; i < job->argc; i++) kfree(job->argv[i]);
		kfree(job->argv);
		kfree(job);
		return 0;
	}
	return pid;
}

static uint64_t spawn_elf_program(struct parsed_command *cmd, FILE *out, FILE *err) {
	(void)out;
	elf_image_t img;
	const char *used = NULL;
	char *argv_ptrs[MAX_ARG_COUNT];
	for (int i = 0; i < cmd->argc; i++) argv_ptrs[i] = cmd->argv[i];
	int rc = resolve_elf_path(cmd->argv[0], cmd->argc, argv_ptrs, &img, &used);
	if (rc == -1) return 0;
	if (rc != 0) {
		fprintf(err, "exec: failed to load '%s' (err=%d)\n", cmd->argv[0], rc);
		return (uint64_t)-1;
	}
	uint64_t pid = sched_create_user(used, img.pml4_phys, img.entry, img.user_stack_top,
	                                 img.image_base, img.image_size);
	if (pid == 0) {
		fprintf(err, "exec: failed to create process for '%s'\n", used);
		return (uint64_t)-1;
	}
	return pid;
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
		int er = try_exec_program(cmd, out, err);
		if (er != -1) return er < 0 ? 1 : er;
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

struct ps_ctx {
	FILE *out;
};

static void ps_print_cb(const struct process *p, void *v) {
	struct ps_ctx *ctx = (struct ps_ctx *)v;
	const char *state = "?";
	switch (p->state) {
		case PROC_RUNNABLE: state = "ready"; break;
		case PROC_RUNNING:  state = "run"; break;
		case PROC_BLOCKED:  state = "block"; break;
		case PROC_EXITED:   state = "exit"; break;
		default: break;
	}
	fprintf(ctx->out, "%5lu %-16s %-7s %8lu\n",
	        (unsigned long)p->pid, p->name, state, (unsigned long)p->ticks);
}

COMMAND_FN_DEF(ps) {
	if (argc != 1) {
		fputs(stderr, "Expected no arguments: ps\n");
		return 1;
	}
	fputs(stdout, "  PID NAME             STATE    TICKS\n");
	struct ps_ctx ctx = { stdout };
	sched_list(&ps_print_cb, &ctx);
	return 0;
}

static uint64_t spawn_counter = 0;

COMMAND_FN_DEF(spawn) {
	if (argc == 1) {
		// Back-compat: spawn demo worker
		spawn_counter++;
		char name[PROC_NAME_LEN];
		memcpy(name, "worker", 6);
		uint64_t v = spawn_counter;
		char digits[20];
		int dn = 0;
		do {
			digits[dn++] = (char)('0' + (v % 10));
			v /= 10;
		} while (v > 0 && dn < 20);
		int pos = 6;
		while (dn > 0 && pos + 1 < PROC_NAME_LEN) name[pos++] = digits[--dn];
		name[pos] = '\0';
		uint64_t pid = sched_create(name, &demo_worker, (void *)(uintptr_t)spawn_counter);
		if (pid == 0) {
			fputs(stderr, "Failed to spawn process (table full or out of memory).\n");
			return 1;
		}
		fprintf(stdout, "Spawned '%s' (pid %lu).\n", name, (unsigned long)pid);
		return 0;
	}

	// spawn <command> [args...]
	struct parsed_command sub;
	sub.argc = argc - 1;
	for (int i = 1; i < argc; i++) {
		size_t j = 0;
		while (argv[i][j] && j + 1 < MAX_ARG_LEN) { sub.argv[i - 1][j] = argv[i][j]; j++; }
		sub.argv[i - 1][j] = 0;
	}

	// Try builtin first.
	command_fn fn = find_command_fn(sub.argv[0], &command_map);
	uint64_t pid = 0;
	if (fn) {
		pid = spawn_builtin_command(&sub, stdout, stderr);
		if (pid == 0) { fputs(stderr, "spawn: failed to start builtin command\n"); return 1; }
	} else {
		pid = spawn_elf_program(&sub, stdout, stderr);
		if (pid == (uint64_t)-1 || pid == 0) {
			fprintf(stderr, "spawn: unknown command '%s'\n", sub.argv[0]);
			return 1;
		}
	}
	fprintf(stdout, "Spawned '%s' (pid %lu).\n", sub.argv[0], (unsigned long)pid);
	return 0;
}

COMMAND_FN_DEF(kill) {
	if (argc != 2) {
		fputs(stderr, "Expected one argument: kill <pid>\n");
		return 1;
	}
	uint64_t pid;
	if (str_to_uint_dec(argv[1], &pid) != 0) {
		fputs(stderr, "Invalid pid.\n");
		return 1;
	}
	if (sched_kill(pid) != 0) {
		fprintf(stderr, "Cannot kill pid %lu.\n", (unsigned long)pid);
		return 1;
	}
	fprintf(stdout, "Killed pid %lu.\n", (unsigned long)pid);
	return 0;
}

COMMAND_FN_DEF(yield) {
	sched_yield();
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
	add_command("ps", &cmd_ps, &command_map);
	add_command("spawn", &cmd_spawn, &command_map);
	add_command("kill", &cmd_kill, &command_map);
	add_command("yield", &cmd_yield, &command_map);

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

