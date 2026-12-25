// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 SysProfile
// Prueba del dibujo sin abrir OBS: render-test <diseño.json> <datos.json> <salida.ppm>
// Dibuja una placa con datos de ejemplo ({"channel":{…},"chat":{…}}) sobre un fondo gris; sirve para comparar Windows,
// Mac y Linux. Con «--live <diseño.json> <salida.ppm>» usa la primera clave ya cargada en el plugin y los datos reales. Con
// «--view <UUID> <salida.ppm>» trae una vista de la web y espera sus datos en tiempo real.
#include "../src/icu-live-source.cpp"

static std::string slurp(const char *path)
{
	std::ifstream f(path, std::ios::binary);
	return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

int main(int argc, char **argv)
{
	if (argc < 4)
		return 2;
	setlocale(LC_ALL, ""); // como OBS
#ifdef _WIN32
	CoInitializeEx(nullptr, COINIT_MULTITHREADED);
#endif
	IcuSource s;
	std::string layout, live_key;
	if (std::string(argv[1]) == "--live") {
		layout = slurp(argv[2]);
		std::vector<AppKey> keys = app_keys();
		if (keys.empty()) {
			printf("no hay ninguna clave cargada\n");
			return 1;
		}
		live_key = decrypt_b64(keys[0].enc);
		printf("canal: %s\n", keys[0].channel.c_str());
	} else if (std::string(argv[1]) == "--view") {
		live_key = std::string("view:") + argv[2];
		int code = 0, retry = 0;
		std::string body = http_get(std::string("https://cdn.icu.live/v1/view/") + argv[2] + "?plugin=1", "", code, retry, &s.cancel);
		printf("vista: %d, %zu bytes\n", code, body.size());
		obs_data_t *root = obs_data_create_from_json(body.c_str());
		obs_data_t *lay = root ? obs_data_get_obj(root, "layout") : nullptr;
		// Una pantalla del conductor no trae diseño: igual sirve para probar los datos en tiempo real
		layout = lay ? obs_data_get_json(lay) : slurp("data/templates/canal.json");
	} else {
		layout = slurp(argv[1]);
		obs_data_t *all = obs_data_create_from_json(slurp(argv[2]).c_str());
		for (obs_data_item_t *it = obs_data_first(all); it; obs_data_item_next(&it)) {
			obs_data_t *row = obs_data_item_get_obj(it);
			row_to_map(obs_data_item_get_name(it), row, s.data);
			obs_data_release(row);
		}
		obs_data_release(all);
	}
	obs_data_t *root = obs_data_create_from_json(layout.c_str());
	int w = (int)obs_data_get_int(root, "width"), h = (int)obs_data_get_int(root, "height");
	std::set<std::string> eps;
	parse_elements(obs_data_get_array(root, "elements"), 0, 0, "", s.elements, eps, 0);
	if (!live_key.empty()) {
		s.showing = true;
		WsWant want{"https://cdn.icu.live/v1/", live_key, eps};
		ws_want(&s, &want);
		std::this_thread::sleep_for(std::chrono::seconds(8));
		s.collect(want.base, want.key, eps, 60);
		int live = 0;
		for (auto &ep : eps)
			live += cache_entry(want.base, want.key, ep)->live;
		printf("partes: %zu, en vivo: %d, campos: %zu\n", eps.size(), live, s.data.size());
		for (const char *f : {"channel.channel", "channel.viewers", "channel.program", "channel.status_text"})
			printf("%s = %s\n", f, s.data[f].c_str());
		uint64_t t = os_gettime_ns();
		ws_want(&s, nullptr);
		for (auto &c : ws_all)
			if (c->th.joinable())
				c->th.join();
		printf("cierre: %d ms\n", (int)((os_gettime_ns() - t) / 1000000));
	}
	TextRenderer tr;
	uint64_t t0 = os_gettime_ns();
	s.render_texts(tr);
	printf("dibujo: %d ms\n", (int)((os_gettime_ns() - t0) / 1000000));
	std::vector<uint8_t> out((size_t)w * h * 3, 0x50);
	for (auto &e : s.elements) {
		std::string f = e.show_if;
		bool neg = !f.empty() && f[0] == '!';
		if (!f.empty() && truthy(s.data[neg ? f.substr(1) : f]) == neg)
			continue;
		bool rect = !e.is_text && !e.is_image && !e.is_shape;
		if (!rect && e.pixels.empty())
			continue;
		double frac = e.fill.empty() ? 1 : clampf(os_strtod(s.data[e.fill].c_str()) / e.fill_max, 0, 1);
		int ew = (int)e.w, eh = (int)e.h;
		for (int y = 0; y < eh; y++)
			for (int x = 0; x < ew; x++) {
				int X = (int)e.x + x, Y = (int)e.y + y;
				if (X < 0 || Y < 0 || X >= w || Y >= h)
					continue;
				uint8_t px[4];
				if (rect) {
					if (e.fill_dir == "y" ? y < eh * (1 - frac) : x >= ew * frac)
						continue;
					unsigned a = e.argb >> 24;
					for (int k = 0; k < 3; k++)
						px[k] = (uint8_t)(((e.argb >> (8 * k)) & 0xFF) * a / 255);
					px[3] = (uint8_t)a;
				} else
					memcpy(px, &e.pixels[((size_t)y * ew + x) * 4], 4);
				uint8_t *o = &out[((size_t)Y * w + X) * 3];
				for (int k = 0; k < 3; k++) {
					int v = px[2 - k] + o[k] * (255 - px[3]) / 255;
					o[k] = (uint8_t)(v > 255 ? 255 : v);
				}
			}
	}
	std::ofstream f(argv[3], std::ios::binary);
	f << "P6\n" << w << " " << h << "\n255\n";
	f.write((const char *)out.data(), (std::streamsize)out.size());
	return 0;
}
