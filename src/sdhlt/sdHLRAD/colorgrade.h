#pragma once

#include <vector>

// Initialized once by the command line, read-only during FinalLightFace.
class ColorGrade
{
public:
	bool enabled = false;
	static bool isOption(const char* option);
	bool parse(const char* option, const char* value);
	void prepare();
	void print() const;

	inline void apply(vec3_t rgb) const
	{
		float r = float(rgb[0]) * gain[0] + offset;
		float g = float(rgb[1]) * gain[1] + offset;
		float b = float(rgb[2]) * gain[2] + offset;

		if (adjustChroma)
		{
			float strength = saturation;
			if (vibrance != 0)
			{
				// Reduce the adjustment as the most saturated channel approaches full chroma.
				const float high = qmax(r, qmax(g, b));
				const float low = qmin(r, qmin(g, b));
				const float weight = high > 0 ? qmax(0.0f, low) / high : 0.0f;
				strength *= 1.0f + vibrance * weight;
			}
			const float y = r * 0.2126f + g * 0.7152f + b * 0.0722f;
			r = y + (r - y) * strength;
			g = y + (g - y) * strength;
			b = y + (b - y) * strength;
		}

		if (size)
		{
			sample(r, g, b);
		}
		rgb[0] = qmax(0.0f, r);
		rgb[1] = qmax(0.0f, g);
		rgb[2] = qmax(0.0f, b);
	}

private:
	struct Setting { const char* name; float ColorGrade::*target; double lo, hi; };
	static const Setting* lookup(const char* option);
	struct RGB { float v[3]; };
	float contrast = 1, saturation = 1, exposure = 0, temperature = 0, vibrance = 0;
	float gain[3] = {}, offset = 0;
	bool adjustChroma = false;

	const char* path = nullptr;
	int size = 0;
	float scale[3] = {}, bias[3] = {};
	std::vector<RGB> cube;
	void load();
	void sample(float& r, float& g, float& b) const;
};

extern ColorGrade g_colorGrade;
