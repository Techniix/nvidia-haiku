#include "SettingsFile.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>


static bool
IsBlank(char c)
{
	return c == ' ' || c == '\t' || c == '\r';
}


/* Splits a line into its first word and the rest, without comments.
 * False for blank lines, comments and lines that open or close blocks. */
bool
SettingsFile::KeyOf(const std::string &text, std::string &key,
	std::string &value)
{
	size_t i = 0;
	while (i < text.size() && IsBlank(text[i]))
		i++;
	if (i == text.size() || text[i] == '#')
		return false;
	size_t keyStart = i;
	while (i < text.size() && !IsBlank(text[i]) && text[i] != '#'
		&& text[i] != '{' && text[i] != '}')
		i++;
	key = text.substr(keyStart, i - keyStart);
	if (key.empty())
		return false;

	size_t end = text.find('#', i);
	std::string rest = text.substr(i, end == std::string::npos
		? std::string::npos : end - i);
	if (rest.find('{') != std::string::npos
		|| rest.find('}') != std::string::npos)
		return false;
	size_t a = 0, b = rest.size();
	while (a < b && IsBlank(rest[a]))
		a++;
	while (b > a && IsBlank(rest[b - 1]))
		b--;
	value = rest.substr(a, b - a);
	return true;
}


void
SettingsFile::Parse(const std::string &text)
{
	fLines.clear();
	int depth = 0;
	size_t start = 0;
	while (start < text.size()) {
		size_t nl = text.find('\n', start);
		std::string line = text.substr(start,
			nl == std::string::npos ? std::string::npos : nl - start);
		fLines.push_back({line, depth});
		size_t comment = line.find('#');
		for (size_t i = 0; i < line.size() && i < comment; i++) {
			if (line[i] == '{')
				depth++;
			else if (line[i] == '}' && depth > 0)
				depth--;
		}
		if (nl == std::string::npos)
			break;
		start = nl + 1;
	}
}


std::string
SettingsFile::Text() const
{
	std::string text;
	for (const Line &line : fLines) {
		text += line.text;
		text += '\n';
	}
	return text;
}


bool
SettingsFile::Load(const std::string &path)
{
	fLines.clear();
	struct stat st;
	if (stat(path.c_str(), &st) != 0)
		return errno == ENOENT;
	std::ifstream in(path, std::ios::binary);
	if (!in)
		return false;
	std::stringstream buffer;
	buffer << in.rdbuf();
	if (in.bad())
		return false;
	Parse(buffer.str());
	return true;
}


bool
SettingsFile::Save(const std::string &path) const
{
	size_t slash = path.rfind('/');
	if (slash != std::string::npos && slash > 0) {
		// mkdir -p for the parent.
		std::string dir = path.substr(0, slash);
		for (size_t i = 1; i <= dir.size(); i++) {
			if (i == dir.size() || dir[i] == '/') {
				std::string part = dir.substr(0, i);
				if (mkdir(part.c_str(), 0755) != 0 && errno != EEXIST)
					return false;
			}
		}
	}

	std::string tmp = path + ".tmp";
	{
		std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
		if (!out)
			return false;
		out << Text();
		out.flush();
		if (!out) {
			unlink(tmp.c_str());
			return false;
		}
	}
	if (rename(tmp.c_str(), path.c_str()) != 0) {
		unlink(tmp.c_str());
		return false;
	}
	return true;
}


std::optional<std::string>
SettingsFile::Get(const std::string &key) const
{
	for (const Line &line : fLines) {
		std::string k, v;
		if (line.depth == 0 && KeyOf(line.text, k, v) && k == key)
			return v;
	}
	return std::nullopt;
}


void
SettingsFile::Set(const std::string &key, const std::string &value)
{
	std::string text = value.empty() ? key : key + " " + value;
	bool done = false;
	for (size_t i = 0; i < fLines.size();) {
		std::string k, v;
		if (fLines[i].depth == 0 && KeyOf(fLines[i].text, k, v) && k == key) {
			if (!done) {
				fLines[i].text = text;
				done = true;
				i++;
			} else {
				fLines.erase(fLines.begin() + i);
			}
			continue;
		}
		i++;
	}
	if (!done)
		fLines.push_back({text, 0});
}


void
SettingsFile::Remove(const std::string &key)
{
	for (size_t i = 0; i < fLines.size();) {
		std::string k, v;
		if (fLines[i].depth == 0 && KeyOf(fLines[i].text, k, v) && k == key)
			fLines.erase(fLines.begin() + i);
		else
			i++;
	}
}


bool
SettingsFile::GetBool(const std::string &key, bool fallback) const
{
	std::optional<std::string> value = Get(key);
	if (!value)
		return fallback;
	if (value->empty())
		return true;
	static const char *const kTrue[] = {"1", "true", "yes", "on", "enable",
		"enabled"};
	static const char *const kFalse[] = {"0", "false", "no", "off",
		"disable", "disabled"};
	for (const char *word : kTrue) {
		if (strcasecmp(value->c_str(), word) == 0)
			return true;
	}
	for (const char *word : kFalse) {
		if (strcasecmp(value->c_str(), word) == 0)
			return false;
	}
	return fallback;
}


long
SettingsFile::GetNumber(const std::string &key, long fallback, long min,
	long max) const
{
	std::optional<std::string> value = Get(key);
	if (!value || value->empty())
		return fallback;
	char *end;
	errno = 0;
	long number = strtol(value->c_str(), &end, 10);
	if (errno != 0 || *end != '\0' || number < min || number > max)
		return fallback;
	return number;
}


/* A top-level line that opens (or, with the brace on the next line, names)
 * a block: its first word and its name, unquoted as driver_settings does. */
bool
SettingsFile::BlockOf(const std::string &text, std::string &key,
	std::string &name, bool &brace)
{
	size_t i = 0;
	while (i < text.size() && IsBlank(text[i]))
		i++;
	size_t keyStart = i;
	while (i < text.size() && !IsBlank(text[i]) && text[i] != '#'
		&& text[i] != '{' && text[i] != '}' && text[i] != '"')
		i++;
	key = text.substr(keyStart, i - keyStart);
	if (key.empty())
		return false;
	while (i < text.size() && IsBlank(text[i]))
		i++;
	name.clear();
	if (i < text.size() && text[i] == '"') {
		for (i++; i < text.size() && text[i] != '"'; i++) {
			if (text[i] == '\\' && i + 1 < text.size())
				i++;
			name += text[i];
		}
		if (i == text.size())
			return false;
		i++;
	} else {
		while (i < text.size() && !IsBlank(text[i]) && text[i] != '#'
			&& text[i] != '{' && text[i] != '}') {
			if (text[i] == '\\' && i + 1 < text.size())
				i++;
			name += text[i++];
		}
	}
	if (name.empty())
		return false;
	while (i < text.size() && IsBlank(text[i]))
		i++;
	brace = i < text.size() && text[i] == '{';
	if (brace)
		i++;
	while (i < text.size() && IsBlank(text[i]))
		i++;
	return i == text.size() || text[i] == '#';
}


bool
SettingsFile::FindBlock(const std::string &blockKey, const std::string &name,
	size_t &begin, size_t &end) const
{
	for (size_t i = 0; i < fLines.size(); i++) {
		std::string key, blockName;
		bool brace;
		if (fLines[i].depth != 0
			|| !BlockOf(fLines[i].text, key, blockName, brace)
			|| key != blockKey || blockName != name)
			continue;
		size_t open = i;
		if (!brace) {
			// The brace alone on the next line.
			if (i + 1 >= fLines.size())
				continue;
			const std::string &next = fLines[i + 1].text;
			size_t a = next.find_first_not_of(" \t\r");
			if (a == std::string::npos || next[a] != '{')
				continue;
			open = i + 1;
		}
		// The block's lines start deeper; it ends with the line that
		// brings the depth back to 0.
		size_t j = open + 1;
		while (j < fLines.size() && fLines[j].depth > 0)
			j++;
		begin = i;
		end = j;
		return true;
	}
	return false;
}


std::string
SettingsFile::Quote(const std::string &word)
{
	std::string quoted = "\"";
	for (char c : word) {
		if (c == '"' || c == '\\')
			quoted += '\\';
		quoted += c;
	}
	return quoted + "\"";
}


std::vector<std::string>
SettingsFile::BlockNames(const std::string &blockKey) const
{
	std::vector<std::string> names;
	for (size_t i = 0; i < fLines.size(); i++) {
		std::string key, name;
		size_t begin, end;
		bool brace;
		if (fLines[i].depth == 0 && BlockOf(fLines[i].text, key, name, brace)
			&& key == blockKey && FindBlock(blockKey, name, begin, end)
			&& begin == i)
			names.push_back(name);
	}
	return names;
}


std::optional<std::string>
SettingsFile::GetIn(const std::string &blockKey, const std::string &name,
	const std::string &key) const
{
	size_t begin, end;
	if (!FindBlock(blockKey, name, begin, end))
		return std::nullopt;
	for (size_t i = begin + 1; i < end; i++) {
		std::string k, v;
		if (fLines[i].depth == 1 && KeyOf(fLines[i].text, k, v) && k == key)
			return v;
	}
	return std::nullopt;
}


void
SettingsFile::SetIn(const std::string &blockKey, const std::string &name,
	const std::string &key, const std::string &value)
{
	std::string text = "\t" + (value.empty() ? key : key + " " + value);
	size_t begin, end;
	if (!FindBlock(blockKey, name, begin, end)) {
		fLines.push_back({blockKey + " " + Quote(name) + " {", 0});
		fLines.push_back({text, 1});
		fLines.push_back({"}", 1});
		return;
	}
	bool done = false;
	for (size_t i = begin + 1; i < end;) {
		std::string k, v;
		if (fLines[i].depth == 1 && KeyOf(fLines[i].text, k, v) && k == key) {
			if (!done) {
				fLines[i].text = text;
				done = true;
				i++;
			} else {
				fLines.erase(fLines.begin() + i);
				end--;
			}
			continue;
		}
		i++;
	}
	if (!done) {
		// Before the closing brace, which is the block's last line.
		fLines.insert(fLines.begin() + (end - 1), {text, 1});
	}
}


void
SettingsFile::RemoveIn(const std::string &blockKey, const std::string &name,
	const std::string &key)
{
	size_t begin, end;
	if (!FindBlock(blockKey, name, begin, end))
		return;
	bool left = false;
	for (size_t i = begin + 1; i < end;) {
		std::string k, v;
		if (fLines[i].depth == 1 && KeyOf(fLines[i].text, k, v)) {
			if (k == key) {
				fLines.erase(fLines.begin() + i);
				end--;
				continue;
			}
			left = true;
		}
		i++;
	}
	if (!left)
		fLines.erase(fLines.begin() + begin, fLines.begin() + end);
}


void
SettingsFile::RemoveBlock(const std::string &blockKey, const std::string &name)
{
	size_t begin, end;
	while (FindBlock(blockKey, name, begin, end))
		fLines.erase(fLines.begin() + begin, fLines.begin() + end);
}

