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

	// Named top-level blocks, `blockKey "name" {` ... `}` (the brace on
	// the same line or alone on the next), with one-line entries inside.
	// The names of the blocks of this kind, in file order.
	std::vector<std::string> BlockNames(const std::string &blockKey) const;
	// An entry inside the first block of that kind and name.
	std::optional<std::string> GetIn(const std::string &blockKey,
		const std::string &name, const std::string &key) const;
	// Sets an entry in that block, adding the block at the end if needed.
	void SetIn(const std::string &blockKey, const std::string &name,
		const std::string &key, const std::string &value);
	// Removes an entry from that block, and the block if no entry is left.
	void RemoveIn(const std::string &blockKey, const std::string &name,
		const std::string &key);
	// Removes every block of that kind and name.
	void RemoveBlock(const std::string &blockKey, const std::string &name);

private:
	struct Line {
		std::string text;
		int depth;		// brace depth at the start of the line
	};
	static bool KeyOf(const std::string &text, std::string &key,
		std::string &value);
	// A top-level line `blockKey name [{]`: the name, unquoted.
	static bool BlockOf(const std::string &text, std::string &key,
		std::string &name, bool &brace);
	// The lines [begin, end) of the first block of that kind and name, the
	// opening and closing lines included; false if there is none.
	bool FindBlock(const std::string &blockKey, const std::string &name,
		size_t &begin, size_t &end) const;
	static std::string Quote(const std::string &word);

	std::vector<Line> fLines;
};
