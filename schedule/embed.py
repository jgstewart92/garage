#!/usr/bin/env python3
"""Emit the bytes of a project asset for the native builds."""
import pathlib, sys
source, output, symbol = sys.argv[1:]
data = pathlib.Path(source).read_bytes() + b'\0'
lines = [','.join(str(x) for x in data[i:i+32]) + ',' for i in range(0, len(data), 32)]
pathlib.Path(output).write_text('static const unsigned char '+symbol+'[] = {\n'+'\n'.join(lines)+'\n};\n')
