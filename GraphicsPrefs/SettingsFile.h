#pragma once

/*
 * A driver_settings file ("key value" lines, # comments, { } blocks) that
 * the Graphics preferences change one key at a time. Only top-level
 * one-line entries are read or written; every other line, comment and
 * block is kept as it is, so settings the panel does not know survive.
 *
 * No Haiku API: tests/graphics-prefs runs it on the build host.
 */

#include <optional>
#include <string>
#include <vector>


class SettingsFile {
public:
	// Reads `path`; a missing file is an empty one. False on a read error.
	bool Load(const std::string &path);
	// Writes to `path` through a temporary file and a rename, creating
	// the parent directory if needed. False on failure (nothing changed).
	bool Save(const std::string &path) const;

	void Parse(const std::string &text);
	std::string Text() const;

	// The value of a top-level `key value` line (the rest of the line,
	// without surrounding blanks or a trailing comment); nullopt if absent.
	std::optional<std::string> Get(const std::string &key) const;
	// Replaces the first top-level line with this key, or appends one.
	// Later duplicates are removed, so the file says one thing.
	void Set(const std::string &key, const std::string &value);
	void Remove(const std::string &key);

	// driver_settings booleans: true/yes/on/enabled/1 and their opposites;
	// a key with no value is true. `fallback` when absent or unreadable.
	bool GetBool(const std::string &key, bool fallback) const;
	// A decimal number in [min, max]; `fallback` otherwise.
	long GetNumber(const std::string &key, long fallback, long min,
		long max) const;

private:
	struct Line {
		std::string text;
		int depth;		// brace depth at the start of the line
	};
	static bool KeyOf(const std::string &text, std::string &key,
		std::string &value);

	std::vector<Line> fLines;
};
