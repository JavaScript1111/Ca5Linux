"""Safe C subset interpreter (matching ObsinOS) + native Arch Linux GCC runner."""

from __future__ import annotations

import shutil
import subprocess
import tempfile
from pathlib import Path
from typing import Optional, Tuple


class _CompileError(Exception):
    pass


class _Parser:
    def __init__(self, source: str) -> None:
        self.src = source
        self.pos = 0
        self.n = len(source)
        self.vars: dict[str, int] = {}
        self.output: list[str] = []
        self.returned = False
        self.return_value = 0
        self.depth = 0

    def skip_ws(self) -> None:
        while self.pos < self.n:
            ch = self.src[self.pos]
            if ch in " \t\r\n":
                self.pos += 1
                continue
            if self.src.startswith("//", self.pos):
                nl = self.src.find("\n", self.pos + 2)
                self.pos = self.n if nl == -1 else nl + 1
                continue
            if self.src.startswith("/*", self.pos):
                end = self.src.find("*/", self.pos + 2)
                if end == -1:
                    raise _CompileError("Unterminated block comment")
                self.pos = end + 2
                continue
            if ch == "#":
                # Preprocessor directives like #include <stdio.h>
                nl = self.src.find("\n", self.pos + 1)
                self.pos = self.n if nl == -1 else nl + 1
                continue
            break

    def match_char(self, expected: str) -> bool:
        self.skip_ws()
        if self.pos < self.n and self.src[self.pos] == expected:
            self.pos += 1
            return True
        return False

    def expect_char(self, expected: str) -> None:
        if not self.match_char(expected):
            raise _CompileError(f"Expected '{expected}'")

    def match_word(self, word: str) -> bool:
        self.skip_ws()
        end = self.pos + len(word)
        if self.src[self.pos:end] != word:
            return False
        if end < self.n and (self.src[end].isalnum() or self.src[end] == "_"):
            return False
        self.pos = end
        return True

    def parse_ident(self) -> str:
        self.skip_ws()
        if self.pos >= self.n or not (self.src[self.pos].isalpha() or self.src[self.pos] == "_"):
            raise _CompileError("Expected identifier")
        start = self.pos
        while self.pos < self.n and (self.src[self.pos].isalnum() or self.src[self.pos] == "_"):
            self.pos += 1
        return self.src[start:self.pos]

    def parse_string(self) -> str:
        self.skip_ws()
        if self.pos >= self.n or self.src[self.pos] != '"':
            raise _CompileError("Expected string literal")
        self.pos += 1
        chars: list[str] = []
        while self.pos < self.n:
            ch = self.src[self.pos]
            self.pos += 1
            if ch == '"':
                return "".join(chars)
            if ch == "\\":
                if self.pos >= self.n:
                    raise _CompileError("Trailing escape in string")
                esc = self.src[self.pos]
                self.pos += 1
                mapping = {"n": "\n", "t": "\t", "r": "\r", "\\": "\\", '"': '"', "0": "\0"}
                chars.append(mapping.get(esc, esc))
            else:
                chars.append(ch)
        raise _CompileError("Unterminated string literal")

    @staticmethod
    def _i32(val: int) -> int:
        val &= 0xFFFFFFFF
        return val - 0x100000000 if val & 0x80000000 else val

    def parse_expr(self) -> int:
        self.depth += 1
        if self.depth > 32:
            raise _CompileError("Expression nesting too deep")
        try:
            left = self.parse_term()
            while True:
                self.skip_ws()
                if self.match_char("+"):
                    left = self._i32(left + self.parse_term())
                elif self.match_char("-"):
                    left = self._i32(left - self.parse_term())
                else:
                    break
            return left
        finally:
            self.depth -= 1

    def parse_term(self) -> int:
        left = self.parse_factor()
        while True:
            self.skip_ws()
            if self.match_char("*"):
                left = self._i32(left * self.parse_factor())
            elif self.match_char("/"):
                rhs = self.parse_factor()
                if rhs == 0:
                    raise _CompileError("Division by zero")
                left = self._i32(int(left / rhs))
            else:
                break
        return left

    def parse_factor(self) -> int:
        self.skip_ws()
        if self.match_char("+"):
            return self.parse_factor()
        if self.match_char("-"):
            return self._i32(-self.parse_factor())
        if self.match_char("("):
            val = self.parse_expr()
            self.expect_char(")")
            return val
        if self.pos < self.n and self.src[self.pos].isdigit():
            start = self.pos
            while self.pos < self.n and self.src[self.pos].isdigit():
                self.pos += 1
            return self._i32(int(self.src[start:self.pos], 10))
        ident = self.parse_ident()
        if ident not in self.vars:
            raise _CompileError(f"Unknown variable '{ident}'")
        return self.vars[ident]

    def exec_printf(self) -> None:
        self.expect_char("(")
        fmt = self.parse_string()
        args: list[int] = []
        while self.match_char(","):
            args.append(self.parse_expr())
        self.expect_char(")")
        self.expect_char(";")
        out: list[str] = []
        i = 0
        arg_idx = 0
        while i < len(fmt):
            if fmt[i] == "%":
                if i + 1 >= len(fmt):
                    raise _CompileError("Invalid format string")
                spec = fmt[i + 1]
                i += 2
                if spec == "%":
                    out.append("%")
                elif spec in ("d", "i"):
                    if arg_idx >= len(args):
                        raise _CompileError("Missing printf argument")
                    out.append(str(args[arg_idx]))
                    arg_idx += 1
                else:
                    raise _CompileError(f"Unsupported format specifier '%{spec}'")
            else:
                out.append(fmt[i])
                i += 1
        if arg_idx != len(args):
            raise _CompileError("Extra printf arguments")
        if not self.returned:
            self.output.append("".join(out))

    def parse_statement(self) -> None:
        self.skip_ws()
        if self.match_char(";"):
            return
        if self.match_word("int"):
            while True:
                name = self.parse_ident()
                if len(self.vars) >= 32 and name not in self.vars:
                    raise _CompileError("Too many local variables")
                val = self.parse_expr() if self.match_char("=") else 0
                if not self.returned:
                    self.vars[name] = val
                if not self.match_char(","):
                    break
            self.expect_char(";")
            return
        if self.match_word("return"):
            val = self.parse_expr()
            self.expect_char(";")
            if not self.returned:
                self.returned = True
                self.return_value = val
            return
        if self.match_word("puts"):
            self.expect_char("(")
            text = self.parse_string()
            self.expect_char(")")
            self.expect_char(";")
            if not self.returned:
                self.output.append(text + "\n")
            return
        if self.match_word("printf"):
            self.exec_printf()
            return
        name = self.parse_ident()
        if name not in self.vars:
            raise _CompileError(f"Unknown identifier '{name}'")
        self.expect_char("=")
        val = self.parse_expr()
        self.expect_char(";")
        if not self.returned:
            self.vars[name] = val

    def run(self) -> Tuple[int, str]:
        if len(self.src) > 4096:
            raise _CompileError("Source exceeds 4 KB limit")
        self.skip_ws()
        if not self.match_word("int") or not self.match_word("main"):
            raise _CompileError("Expected 'int main(void)'")
        self.expect_char("(")
        self.match_word("void")
        self.expect_char(")")
        self.expect_char("{")
        while True:
            self.skip_ws()
            if self.match_char("}"):
                break
            if self.pos >= self.n:
                raise _CompileError("Missing closing '}' for main")
            self.parse_statement()
        self.skip_ws()
        if self.pos != self.n:
            raise _CompileError("Unexpected trailing tokens after main()")
        return self.return_value, "".join(self.output)[:1024]


def c_subset_compile(source: str) -> Tuple[bool, int, str]:
    """Run the safe C subset interpreter; returns (ok, exit_code, text_output)."""
    try:
        code, out = _Parser(source).run()
        return True, code, out
    except _CompileError:
        return False, 1, ""


def gcc_compile_and_run(source: str, timeout_sec: float = 4.0) -> Tuple[bool, int, str]:
    """Compile and execute native ISO C using Arch Linux's gcc when requested."""
    gcc_path: Optional[str] = shutil.which("gcc")
    if not gcc_path:
        return False, 127, "gcc is not installed on this host."
    with tempfile.TemporaryDirectory(prefix="key5_c_") as tmp:
        c_file = Path(tmp) / "main.c"
        bin_file = Path(tmp) / "main.out"
        c_file.write_text(source, encoding="utf-8")
        comp = subprocess.run(
            [gcc_path, "-std=c11", "-O2", "-Wall", str(c_file), "-o", str(bin_file)],
            capture_output=True,
            text=True,
            timeout=timeout_sec,
        )
        if comp.returncode != 0:
            err = (comp.stderr or comp.stdout or "GCC compilation failed.").strip()
            return False, comp.returncode, err[:900]
        try:
            proc = subprocess.run(
                [str(bin_file)],
                capture_output=True,
                text=True,
                timeout=timeout_sec,
            )
            combined = (proc.stdout or "") + (("\n" + proc.stderr) if proc.stderr else "")
            return True, proc.returncode, combined[:900]
        except subprocess.TimeoutExpired:
            return False, 124, "Execution timed out (4s limit)."
