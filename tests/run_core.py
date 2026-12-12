"""Каждый запуск C++-проверок использует отдельный временный файл рейтинга."""
import pathlib
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory() as directory:
    subprocess.run([sys.argv[1], str(pathlib.Path(directory) / 'scores.txt')], check=True)
