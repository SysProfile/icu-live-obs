// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 SysProfile
// Importa un título GT de vMix (.gtzip) y lo convierte al diseño JSON de la fuente ICU.Live.
#pragma once
#include <string>
#include <vector>

// Carpeta donde quedan las imágenes sacadas de los .gtzip (plugin_config/icu-live/images). Las fuentes las piden con
// src «local:<archivo>».
std::string gt_images_dir();

// Lee una imagen guardada al importar; name es solo el nombre del archivo (sin carpetas).
bool gt_read_local_image(const std::string &name, std::vector<unsigned char> &out);

// Devuelve el diseño JSON (vacío si no se pudo) y en report lo que se convirtió y lo que quedó afuera.
std::string gt_import(const std::string &path, std::string &report);
