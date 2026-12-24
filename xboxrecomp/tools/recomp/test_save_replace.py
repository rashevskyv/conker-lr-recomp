"""A save replaced in place survives a replace that does not finish.

Titles write a save by opening it with truncation, writing, closing. A failed
write, or a process that ends in between, left an empty file where a good save
had been. kernel_file.c now keeps the old file as <name>.recomp-old until the
new one is closed complete, and puts it back when it was not.

The test links the real src/kernel/kernel_file.c and plays the title's calls
on a real \\UDATA folder; "killed" ends the process with the file open.

    python3 -m pytest tools/recomp/test_save_replace.py
"""
import os
import shutil
import subprocess

import pytest

ROOT = os.path.normpath(os.path.join(os.path.dirname(__file__), '..', '..'))
SRC = os.path.join(ROOT, 'src')

PROGRAM = r'''
#include "kernel.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

BOOL xbox_translate_path(const char *x, char *h, DWORD n) { snprintf(h, n, "%s", x); return TRUE; }
void xbox_log(int l, const char *s, const char *f, ...) { (void)l; (void)s; (void)f; }

static HANDLE open_it(const char *path, ACCESS_MASK access, ULONG disp, NTSTATUS *st)
{
    XBOX_ANSI_STRING name;
    XBOX_OBJECT_ATTRIBUTES oa;
    XBOX_IO_STATUS_BLOCK io;
    HANDLE h = NULL;
    memset(&name, 0, sizeof name); memset(&oa, 0, sizeof oa);
    name.Buffer = (char *)path; name.Length = (USHORT)strlen(path);
    oa.ObjectName = &name;
    *st = xbox_NtCreateFile(&h, access, &oa, &io, NULL, 0, 0, disp, 0);
    return h;
}

static int fsync_err;                   /* linked with --wrap=fsync */
int __wrap_fsync(int fd) { (void)fd; errno = fsync_err; return fsync_err ? -1 : 0; }

/* save|fail|empty|kill|eio|einval|read PATH [TEXT] */
int main(int argc, char **argv)
{
    XBOX_IO_STATUS_BLOCK io;
    NTSTATUS st;
    char buf[64] = {0};
    const char *op = argv[1], *path = argv[2], *text = argc > 3 ? argv[3] : "";
    HANDLE h;

    if (!strcmp(op, "read")) {
        h = open_it(path, XBOX_GENERIC_READ, XBOX_FILE_OPEN, &st);
        if (!h) { puts("missing"); return 0; }
        xbox_NtReadFile(h, NULL, NULL, NULL, &io, buf, sizeof buf - 1, NULL);
        xbox_NtClose(h);
        puts(buf);
        return 0;
    }
    h = open_it(path, XBOX_GENERIC_WRITE, XBOX_FILE_OVERWRITE_IF, &st);
    if (!h) return 2;
    if (!strcmp(op, "fail")) {          /* the card refuses the write */
        int full = open("/dev/full", O_WRONLY);
        dup2(full, w32_handle_fd(h));
    }
    if (strcmp(op, "empty"))
        xbox_NtWriteFile(h, NULL, NULL, NULL, &io, (void *)text, (ULONG)strlen(text), NULL);
    if (!strcmp(op, "kill"))
        _exit(0);
    fsync_err = !strcmp(op, "eio") ? EIO : !strcmp(op, "einval") ? EINVAL : 0;
    xbox_NtClose(h);
    return 0;
}
'''


def test_guest_close_ends_the_replace():
    """The bridge once closed the host handle itself: no save ever finished."""
    src = open(os.path.join(SRC, 'kernel', 'kernel_bridge.c'), encoding='utf-8').read()
    body = src[src.index('static void bridge_NtClose(void)'):]
    body = body[:body.index('\n}')]
    assert 'xbox_NtClose(h)' in body and ' CloseHandle(' not in body


def test_save_replace(tmp_path):
    cc = os.environ.get('CC') or shutil.which('cc') or shutil.which('gcc')
    if not cc or os.name == 'nt' or not os.path.exists('/dev/full'):
        pytest.skip('Linux C compiler needed')
    c, exe = tmp_path / 't.c', tmp_path / 't'
    c.write_text(PROGRAM)
    subprocess.run([cc, '-std=gnu11', '-w', '-I' + os.path.join(SRC, 'kernel'),
                    '-I' + os.path.join(SRC, 'platform'), '-I' + SRC, str(c),
                    os.path.join(SRC, 'kernel', 'kernel_file.c'),
                    os.path.join(SRC, 'platform', 'win32_compat.c'),
                    '-Wl,--wrap=fsync', '-o', str(exe), '-lpthread', '-lm'], check=True)
    slot = tmp_path / 'UDATA' / '4d530051' / 'slot'
    slot.mkdir(parents=True)
    save = str(slot / 'conker.bin')

    def do(op, *text):
        return subprocess.run([str(exe), op, save, *text], check=True, stdout=subprocess.PIPE,
                              stderr=subprocess.DEVNULL, text=True).stdout.strip()

    assert do('read') == 'missing'
    do('save', 'one')                       # a new file
    assert do('read') == 'one'
    do('save', 'two')                       # a normal replace leaves no copy
    assert os.listdir(slot) == ['conker.bin'] and do('read') == 'two'
    do('fail', 'three')
    assert os.listdir(slot) == ['conker.bin'] and do('read') == 'two'
    do('empty')                             # the title's write never reached the file
    assert do('read') == 'two'
    do('kill', 'four')                      # written, not closed: not known complete
    assert sorted(os.listdir(slot)) == ['conker.bin', 'conker.bin.recomp-old']
    assert do('read') == 'two'
    assert os.listdir(slot) == ['conker.bin']
    do('kill', 'five')
    do('save', 'six')                       # the next save, with no read in between
    assert os.listdir(slot) == ['conker.bin'] and do('read') == 'six'
    do('eio', 'seven')                      # the card refuses the data at the flush
    assert os.listdir(slot) == ['conker.bin'] and do('read') == 'six'
    do('einval', 'eight')                   # a file system without a flush: still a save
    assert os.listdir(slot) == ['conker.bin'] and do('read') == 'eight'
    (slot / 'conker.bin.bak').write_text('mine')    # a copy the player made by hand
    do('save', 'nine')
    assert do('read') == 'nine' and (slot / 'conker.bin.bak').read_text() == 'mine'
