#!/bin/python3
from dataclasses import dataclass
from os import listdir
from os.path import isfile, join, splitext
from sys import argv, exit

@dataclass
class FileData:
    line_count: int
    char_count: int
    no_whitespace: int
    ext: str

def analyze_file(path: str):
    try:
        with open(path, "r", encoding="utf-8") as f:
            cont = f.read()
            return FileData(
                line_count=cont.count("\n"),
                char_count=len(cont),
                no_whitespace=len(cont.replace("\n", "").replace("\t", "").replace(" ", "")),
                ext=splitext(path)[-1],
            )
    except:
        with open(path, "rb") as f:
            cont = f.read()
            return FileData(
                line_count=0,
                char_count=len(cont),
                no_whitespace=0,
                ext=splitext(path)[-1],
            )

def analyze_dir(path: str):
    files = [join(path, f) for f in listdir(path) if isfile(join(path, f))]
    dirs = [join(path, f) for f in listdir(path) if not isfile(join(path, f))]

    data = []

    for f in files:
        data.append(analyze_file(f))

    for d in dirs:
        data += analyze_dir(d)

    return data

if __name__ == "__main__":
    if len(argv) < 2:
        print("Expected at least 2 arguments.")
        exit(1)

    data = analyze_dir(argv[1])

    @dataclass
    class TableEntry:
        ext: str
        file_count: int
        line_count: int
        char_count: int
        nows_count: int

    table = []

    def edit_table_entry(ext: str):
        for f in table:
            if f.ext == ext:
                return f

        f = TableEntry(ext, 0, 0, 0, 0)
        table.append(f)
        return f

    for f in data:
        e = edit_table_entry(f.ext)
        e.file_count += 1
        e.line_count += f.line_count
        e.char_count += f.char_count
        e.nows_count += f.no_whitespace

    print("EXTENSION | FILES | LINES    | CHARACTERS   | NO WHITESPACE")
    total = TableEntry("TOTAL", 0, 0, 0, 0)
    for r in table:
        #print(e.ext)
        print(
            f"{r.ext:<9} | {r.file_count:5} | {r.line_count:8} | "
            f"{r.char_count:12} | {r.nows_count:13}"
        )
        total.file_count += r.file_count
        total.line_count += r.line_count
        total.char_count += r.char_count
        total.nows_count += r.nows_count
    print(
        f"{total.ext:<9} | {total.file_count:5} | {total.line_count:8} | "
        f"{total.char_count:12} | {total.nows_count:13}"
    )

