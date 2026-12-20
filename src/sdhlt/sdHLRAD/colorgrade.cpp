#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

#include "qrad.h"
#include "colorgrade.h"

ColorGrade g_colorGrade;

const ColorGrade::Setting* ColorGrade::lookup(const char* option)
{
	static const Setting settings[] = {
		{"-contrast", &ColorGrade::contrast, 0, 4},
		{"-saturation", &ColorGrade::saturation, 0, 4},
		{"-exposure", &ColorGrade::exposure, -10, 10},
		{"-temperature", &ColorGrade::temperature, -1, 1},
		{"-vibrance", &ColorGrade::vibrance, -1, 1},
		{"-lut", nullptr, 0, 0}
	};
	for (const auto& setting : settings)
	{
		if (!strcasecmp(option, setting.name))
			return &setting;
	}
	return nullptr;
}

bool ColorGrade::isOption(const char* option)
{
	return lookup(option) != nullptr;
}

bool ColorGrade::parse(const char* option, const char* value)
{
	const Setting* setting = lookup(option);
	if (!setting)
		return false;
	if (!setting->target)
	{
		if (!value || !*value)
			Error("-lut requires a 3D .cube file");
		path = value;
		return true;
	}

	char* end = nullptr;
	const double number = value ? std::strtod(value, &end) : 0;
	if (!value || end == value || *end || !std::isfinite(number) ||
		number < setting->lo || number > setting->hi)
		Error("%s requires a number in [%g, %g]", option, setting->lo, setting->hi);
	this->*(setting->target) = float(number);
	return true;
}

void ColorGrade::prepare()
{
	adjustChroma = saturation != 1 || vibrance != 0;
	enabled = adjustChroma || contrast != 1 || exposure != 0 || temperature != 0 || path;
	if (!enabled)
		return;

	// Fuse exposure, warm/cool tint and midpoint contrast into one affine transform.
	gain[1] = std::exp2(exposure) * contrast;
	gain[0] = gain[1] * std::exp2(temperature);
	gain[2] = gain[1] * std::exp2(-temperature);
	offset = 127.5f * (1 - contrast);
	if (path)
		load();
}

void ColorGrade::print() const
{
	if (!enabled)
		return;
	Log("Color grading: contrast %g, saturation %g, exposure %g EV, temperature %g, vibrance %g\n",
		contrast, saturation, exposure, temperature, vibrance);
	if (size)
		Log("3D LUT: %s (%d^3)\n", path, size);
}

void ColorGrade::load()
{
	std::ifstream file(path);
	if (!file)
		Error("Cannot open -lut file '%s'", path);

	RGB lo = {}, hi = {{1, 1, 1}};
	std::string line;
	unsigned lineNo = 0;
	size_t count = 0;
	while (std::getline(file, line))
	{
		++lineNo;
		if (lineNo == 1 && line.compare(0, 3, "\xef\xbb\xbf") == 0)
			line.erase(0, 3);
		const auto comment = line.find('#');
		if (comment != std::string::npos)
			line.erase(comment);
		// Numeric rows dominate large cubes. Parse directly from the reused line
		// buffer, without constructing a stream or allocating tokens per sample.
		const char* cursor = line.c_str();
		cursor += std::strspn(cursor, " \t\r");
		if (!*cursor)
			continue;
		if (std::strchr("0123456789+-.", *cursor))
		{
			if (cube.size() >= count)
				Error("%s:%u: missing LUT_3D_SIZE or excess data", path, lineNo);
			RGB entry;
			for (float& channel : entry.v)
			{
				char* end = nullptr;
				channel = std::strtof(cursor, &end);
				if (end == cursor || !std::isfinite(channel) || std::fabs(channel) > 1e30f ||
					(*end && !std::strchr(" \t\r", *end)))
					Error("%s:%u: invalid LUT value", path, lineNo);
				cursor = end + std::strspn(end, " \t\r");
			}
			if (*cursor)
				Error("%s:%u: unexpected trailing LUT data", path, lineNo);
			cube.push_back(entry);
			continue;
		}

		std::istringstream row(line);
		std::string key;
		row >> key;
		if (key == "TITLE")
			continue;
		if (key == "LUT_3D_SIZE")
		{
			if (size || !(row >> size) || size < 2 || size > 65)
				Error("%s:%u: expected one LUT_3D_SIZE from 2 to 65", path, lineNo);
			count = size_t(size) * size * size;
			cube.reserve(count);
		}
		else if (key == "LUT_3D_INPUT_RANGE")
		{
			float a = 0, b = 0;
			if (!(row >> a >> b))
				Error("%s:%u: invalid LUT_3D_INPUT_RANGE", path, lineNo);
			lo = {{a, a, a}};
			hi = {{b, b, b}};
		}
		else if (key == "DOMAIN_MIN" || key == "DOMAIN_MAX")
		{
			RGB& domain = key == "DOMAIN_MIN" ? lo : hi;
			for (float& value : domain.v)
			{
				if (!(row >> value) || !std::isfinite(value))
					Error("%s:%u: invalid LUT domain", path, lineNo);
			}
		}
		else
			Error("%s:%u: unsupported LUT directive '%s'", path, lineNo, key.c_str());
		if (row >> key)
			Error("%s:%u: unexpected trailing LUT data", path, lineNo);
	}

	if (file.bad() || !size || cube.size() != count)
		Error("%s: incomplete 3D LUT, expected %zu entries, got %zu", path, count, cube.size());
	for (int i = 0; i < 3; ++i)
	{
		const double range = double(hi.v[i]) - lo.v[i];
		if (!(range > 0))
			Error("%s: invalid LUT domain", path);
		scale[i] = float((size - 1) / (255.0 * range));
		bias[i] = float(-double(lo.v[i]) * (size - 1) / range);
		if (!std::isfinite(scale[i]) || !std::isfinite(bias[i]))
			Error("%s: unsupported LUT domain", path);
	}
}

static inline float MixChannel(float a, float b, float t)
{
	return a + (b - a) * t;
}

void ColorGrade::sample(float& r, float& g, float& b) const
{
	float t[3] = {r, g, b};
	int index = 0;
	for (int i = 2; i >= 0; --i)
	{
		const float coord = t[i] * scale[i] + bias[i];
		const float u = qmax(0.0f, qmin(coord, float(size - 1)));
		const int base = qmin(int(u), size - 2);
		index = index * size + base;
		t[i] = u - float(base);
	}

	// Red varies fastest in .cube files. All eight neighbors are in bounds.
	const RGB* p = cube.data() + index;
	const int plane = size * size;
	float* channels[] = {&r, &g, &b};
	for (int c = 0; c < 3; ++c)
	{
		const auto slice = [&](int z) {
			const RGB* s = p + z;
			return MixChannel(MixChannel(s[0].v[c], s[1].v[c], t[0]),
				MixChannel(s[size].v[c], s[size + 1].v[c], t[0]), t[1]);
		};
		const float result = MixChannel(slice(0), slice(plane), t[2]);
		*channels[c] = 255.0f * qmax(0.0f, qmin(result, 1.0f));
	}
}
