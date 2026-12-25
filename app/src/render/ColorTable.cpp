#include "render/ColorTable.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <fstream>
#include <iterator>
#include <string_view>

namespace psr {

namespace {

constexpr int kLargest = 65;
constexpr int kLargestLine = 65536;
constexpr uintmax_t kLargestFile = 32u * 1024u * 1024u;

/// The next word of a line, or an empty one.
std::string_view Word(std::string_view &line)
{
	size_t from = 0;
	while(from < line.size() && std::isspace(static_cast<unsigned char>(line[from])))
		from++;
	size_t to = from;
	while(to < line.size() && !std::isspace(static_cast<unsigned char>(line[to])))
		to++;
	const std::string_view word = line.substr(from, to - from);
	line.remove_prefix(to);
	return word;
}

bool Number(std::string_view word, float &value)
{
	if(!word.empty() && word.front() == '+')
		word.remove_prefix(1);
	const auto [end, error] = std::from_chars(word.data(), word.data() + word.size(), value);
	return error == std::errc() && end == word.data() + word.size() && std::isfinite(value);
}

} // namespace

std::shared_ptr<const ColorTable> ColorTable::Load(const std::filesystem::path &file, std::string &why)
{
	std::error_code ec;
	const uintmax_t size = std::filesystem::file_size(file, ec);
	if(ec || size == 0 || size > kLargestFile)
	{
		why = ec ? "it cannot be read" : "its size is not that of a colour table";
		return nullptr;
	}
	std::ifstream in(file, std::ios::binary);
	const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	return Parse(text, why);
}

std::shared_ptr<const ColorTable> ColorTable::Parse(const std::string &text, std::string &why)
{
	auto table = std::make_shared<ColorTable>();
	int lineSize = 0; // (a table of three curves, one per colour)
	float low[3] = { 0, 0, 0 }, high[3] = { 1, 1, 1 };
	std::vector<float> read;
	std::string_view rest(text);
	if(rest.starts_with("\xEF\xBB\xBF"))
		rest.remove_prefix(3); // (the mark some editors begin a UTF-8 file with)
	while(!rest.empty())
	{
		const size_t end = rest.find('\n');
		std::string_view line = rest.substr(0, end);
		rest.remove_prefix(end == std::string_view::npos ? rest.size() : end + 1);
		std::string_view first = Word(line);
		if(first.empty() || first.front() == '#')
			continue;
		if(std::isalpha(static_cast<unsigned char>(first.front())))
		{
			float value = 0;
			if(first == "LUT_3D_SIZE" || first == "LUT_1D_SIZE")
			{
				if(!Number(Word(line), value))
				{
					why = "its size does not read";
					return nullptr;
				}
				(first == "LUT_3D_SIZE" ? table->size : lineSize) = static_cast<int>(std::clamp(value, 0.0f, 1.0e6f));
			}
			else if(first == "DOMAIN_MIN" || first == "DOMAIN_MAX")
			{
				float *domain = first == "DOMAIN_MIN" ? low : high;
				for(int k = 0; k < 3; k++)
				{
					if(Number(Word(line), value))
						domain[k] = value;
				}
			}
			continue; // (a title, something else: nothing to do with it)
		}
		float rgb[3];
		std::string_view word = first;
		for(int k = 0; k < 3; k++)
		{
			if(!Number(word, rgb[k]))
			{
				why = "one of its lines does not read";
				return nullptr;
			}
			word = Word(line);
		}
		read.insert(read.end(), rgb, rgb + 3);
		if(read.size() > static_cast<size_t>(kLargest) * kLargest * kLargest * 3)
			break;
	}
	for(int k = 0; k < 3; k++)
	{
		if(!(high[k] > low[k]))
		{
			why = "its range of colours is empty";
			return nullptr;
		}
	}
	const bool curves = lineSize > 1 && table->size == 0;
	const size_t points = curves ? static_cast<size_t>(lineSize) : static_cast<size_t>(table->size) * table->size * table->size;
	if((!curves && (table->size < 2 || table->size > kLargest)) || (curves && lineSize > kLargestLine) || read.size() != points * 3)
	{
		why = "the number of its lines is not the one its size announces";
		return nullptr;
	}
	// What the table holds for a value of the picture, along one curve of it.
	const auto curve = [&](float x, int color) {
		const float at = std::clamp((x - low[color]) / (high[color] - low[color]), 0.0f, 1.0f) * static_cast<float>(lineSize - 1);
		const int from = std::min(static_cast<int>(at), lineSize - 2);
		const float t = at - static_cast<float>(from);
		return read[static_cast<size_t>(from) * 3 + color] * (1.0f - t) + read[static_cast<size_t>(from + 1) * 3 + color] * t;
	};
	if(curves)
		table->size = 33;
	const int n = table->size;
	table->values.reserve(static_cast<size_t>(n) * n * n * 4);
	if(curves)
	{
		for(int b = 0; b < n; b++)
			for(int g = 0; g < n; g++)
				for(int r = 0; r < n; r++)
				{
					const float step = 1.0f / static_cast<float>(n - 1);
					table->values.insert(table->values.end(), { curve(r * step, 0), curve(g * step, 1), curve(b * step, 2), 1.0f });
				}
		return table;
	}
	// (a table made for another range than 0 to 1 is not one for these pictures)
	for(int k = 0; k < 3; k++)
	{
		if(std::fabs(low[k]) > 1.0e-3f || std::fabs(high[k] - 1.0f) > 1.0e-3f)
		{
			why = "it is made for another range of colours than that of an ordinary picture";
			return nullptr;
		}
	}
	for(size_t i = 0; i < points; i++)
		table->values.insert(table->values.end(), { read[i * 3], read[i * 3 + 1], read[i * 3 + 2], 1.0f });
	return table;
}

} // namespace psr
