// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 SysProfile
// Prueba del importador de títulos GT sin OBS: gt-test <archivo.gtzip> <salida.json>
#include "../src/gt-import.h"
#include <cstdio>
#include <fstream>
int main(int argc, char **argv)
{
	if (argc < 3)
		return 2;
	std::string report;
	std::string json = gt_import(argv[1], report);
	printf("%s\n", report.c_str());
	std::ofstream(argv[2], std::ios::binary) << json;
	return json.empty() ? 1 : 0;
}
