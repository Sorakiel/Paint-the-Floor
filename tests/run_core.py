"""Каждый запуск C++-проверок использует отдельный временный файл рейтинга."""
import pathlib
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory() as directory:
    # После выхода из блока вместе с рейтингом удалятся ключ и базы, созданные тестом.
    subprocess.run([sys.argv[1], str(pathlib.Path(directory) / 'scores.txt')], check=True)
