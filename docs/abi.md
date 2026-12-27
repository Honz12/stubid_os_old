# StubidOS ABI / API Boundary (v0)

This document defines the current kernel-userspace boundary. The goal is **Linux x86-64 syscall ABI compatibility** for a small, documented subset, so a custom libc (and eventually a ported libc) can target StubidOS.

## Scope

- **ABI**: Linux x86-64 syscall calling convention and syscall numbers for the implemented subset.
- **API**: POSIX-like C API is provided by userland (`user/libs/`) against this ABI; the kernel does not provide POSIX libc.
- **Not yet POSIX-complete**: no fork/execve/waitpid, signals, pipes, sockets, tty/termios, permissions/users, mmap/brk memory management, or full VFS.

## Syscall calling convention (x86-64)

- `rax` = syscall number
- args: `rdi`, `rsi`, `rdx`, `r10`, `r8`, `r9`
- return: `rax` (`>= 0` success, `-errno` on error)
- `syscall` instruction clobbers `rcx` and `r11` (kernel preserves user registers except `rax` return)

Matches Linux x86-64 syscall ABI for the implemented calls.

## Errno values (Linux-compatible numbers)

`EPERM=1, ENOENT=2, ESRCH=3, EINTR=4, EIO=5, EBADF=9, ECHILD=10, EAGAIN=11, ENOMEM=12, EACCES=13, EFAULT=14, EEXIST=17, ENOTDIR=20, EISDIR=21, EINVAL=22, EMFILE=24, ENOTTY=25, ESPIPE=29, EROFS=30, ENOSYS=38, ENOTEMPTY=39`.

Kernel returns `-errno`. Userland wrappers return `-errno` (raw) unless documented otherwise.

## File descriptor model

- Per-process fd table (`PROC_MAX_FDS=16`).
- fd 0/1/2 are console (stdin/stdout/stderr) by default.
- File fds refer to FAT32-backed files; dir fds refer to FAT32 directories.
- Relative paths are resolved against the process current working directory (`cwd`).
- `close` closes the fd; console fds close as no-ops for the underlying console.

## Implemented syscalls (subset)

| nr | name | Status / notes |
|---:|---|---|
| 0 | `read` | Console + FAT32 regular files. Dir fd -> `-EISDIR`. |
| 1 | `write` | Console + FAT32 regular files. Dir fd -> `-EISDIR`. |
| 2 | `open` | FAT32 paths. Supports `O_RDONLY/O_WRONLY/O_RDWR`, `O_CREAT`, `O_TRUNC`, `O_APPEND`, `O_DIRECTORY`. Mode arg accepted but permissions not enforced. |
| 3 | `close` | Closes fd. |
| 4 | `stat` | Path stat (FAT32). |
| 5 | `fstat` | Fd stat (console/file/dir). |
| 6 | `lstat` | Same as `stat` (no symlinks). |
| 8 | `lseek` | FAT32 regular files only; console/dir -> `-ESPIPE`. |
| 9 | `mmap` | Stub: `-ENOMEM` (no userspace VM manager yet). |
| 12 | `brk` | Stub: returns 0 (no userspace heap manager). |
| 16 | `ioctl` | Stub: `-ENOTTY`. |
| 32 | `dup` | Duplicates fd. |
| 33 | `dup2` | Duplicates fd to target (closes target if open). |
| 39 | `getpid` | Returns current pid. |
| 60 | `exit` | Terminates current process. |
| 72 | `fcntl` | Minimal: `F_GETFD/F_SETFD/F_GETFL` (no CLOEXEC semantics beyond flag storage). |
| 79 | `getcwd` | Returns process cwd. |
| 80 | `chdir` | Changes process cwd. |
| 83 | `mkdir` | FAT32 mkdir. |
| 84 | `rmdir` | FAT32 rmdir (empty dir). |
| 87 | `unlink` | FAT32 file remove. |
| 89 | `readlink` | `-EINVAL` (no symlinks). |
| 217 | `getdents64` | FAT32 directory fd only. Linux `dirent64` layout. |
| 231 | `exit_group` | Terminates current process (same as exit for now). |
| 257 | `openat` | Supports `AT_FDCWD` and absolute/relative paths (dirfd path resolution minimal). |
| 262 | `newfstatat` | Path stat relative to `dirfd`/cwd; flags `AT_SYMLINK_NOFOLLOW` accepted (no symlinks). |

Numbers/semantics follow Linux x86-64 where implemented.

## `struct stat` (Linux x86-64 layout, 144 bytes)

The kernel fills the Linux x86-64 `struct stat` fields used by common code:

- `st_dev`, `st_ino` (synthetic)
- `st_mode` (file type + 0644/0755)
- `st_nlink`
- `st_uid/st_gid` (0)
- `st_rdev` (console)
- `st_size` (FAT32 file size)
- `st_blksize`, `st_blocks`
- `st_atime/mtime/ctime` (+ nsec, currently 0)

No symlinks, no permissions enforcement.

## Path semantics

- Separator `/`. `.` and `..` are normalized.
- Relative paths resolved against process `cwd` (default `/`).
- FAT32 is case-insensitive on lookup (existing FAT32 behavior); returned names preserve stored names.
- No mount table yet; single mounted FAT32 volume is the root filesystem.

## Limits / guarantees

- Max fds per process: 16.
- Max path length handled by kernel path normalization: 256 bytes.
- No file locking, no page cache coherency guarantees beyond current FAT32 driver behavior.
- Single-threaded process model (no threads/clone).

## Compatibility target

A program compiled against a Linux x86-64 syscall libc subset should work if it only uses the implemented syscalls with documented semantics. Full POSIX requires process management (`execve/fork/wait`), signals, pipes, and richer VFS/tty support (next milestones).
