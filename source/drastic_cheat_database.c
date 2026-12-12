#ifdef WOPLAY_MODULE
#define _GNU_SOURCE
#include "libc_shim.h"
#include "native_game.h"
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

enum {
  R4_HEADER_SIZE = 256,
  R4_INDEX_SIZE = 16,
  R4_RECORD_OFFSET = R4_HEADER_SIZE + 2 * R4_INDEX_SIZE,
  R4_RECORD_HEADER_SIZE = 36,
  R4_MAX_INDEX_ROWS = 65536,
  R4_MAX_VARIANTS = 32,
  R4_MAX_DATABASE_SIZE = 2 * 1024 * 1024,
  R4_ITEM_LENGTH_MASK = 0x00ffffff,
  R4_FOLDER_FLAG = 0x10000000,
  R4_ENABLED_FLAG = 0x01000000
};

typedef struct {
  uint32_t checksum, offset, end;
} CheatRecord;

typedef struct {
  unsigned char *bytes;
  size_t size;
  unsigned cheats, folders;
} GameDatabase;

static GameDatabase game_database;
static unsigned variant_ends[R4_MAX_VARIANTS];
static unsigned variant_count;

static uint32_t read_le32(const unsigned char *value) {
  return value[0] | (uint32_t)value[1] << 8 | (uint32_t)value[2] << 16 |
         (uint32_t)value[3] << 24;
}

static void write_le32(unsigned char *destination, uint32_t value) {
  for (unsigned i = 0; i < 4; ++i) destination[i] = (unsigned char)(value >> (8 * i));
}

static size_t string_size(const unsigned char *start, size_t available) {
  const unsigned char *end = memchr(start, 0, available);
  return end ? (size_t)(end - start) + 1 : 0;
}

static size_t align4(size_t size) { return (size + 3) & ~(size_t)3; }

static bool append(GameDatabase *output, const void *data, size_t size) {
  if (size > R4_MAX_DATABASE_SIZE - output->size) return false;
  memcpy(output->bytes + output->size, data, size);
  output->size += size;
  return true;
}

static bool append_folder(GameDatabase *output, uint32_t flags,
                          const unsigned char *name, size_t name_size,
                          const unsigned char *note, size_t note_size,
                          uint32_t checksum) {
  char prefix[16];
  const size_t prefix_size = (size_t)snprintf(prefix, sizeof(prefix), "[%08lX] ",
                                            (unsigned long)checksum);
  unsigned char word[4];
  write_le32(word, flags);
  static const unsigned char padding[3] = {0};
  const size_t payload_size = prefix_size + name_size + note_size;
  if (output->folders >= DRASTIC_CHEAT_FOLDER_LIMIT ||
      !append(output, word, sizeof(word)) || !append(output, prefix, prefix_size) ||
      !append(output, name, name_size) || !append(output, note, note_size) ||
      !append(output, padding, align4(payload_size) - payload_size))
    return false;
  ++output->folders;
  return true;
}

static bool append_record(GameDatabase *output, const unsigned char *record,
                          size_t size, uint32_t checksum, bool label_folders) {
  const size_t title = string_size(record, size);
  const size_t header = align4(title);
  if (!title || header > size || size - header < R4_RECORD_HEADER_SIZE)
    return false;
  const unsigned item_count = read_le32(record + header) & R4_ITEM_LENGTH_MASK;
  if (item_count > DRASTIC_CHEAT_LIMIT + DRASTIC_CHEAT_FOLDER_LIMIT)
    return false;
  size_t cursor = header + R4_RECORD_HEADER_SIZE;
  size_t ungrouped_folder = 0;
  unsigned folder_children = 0;
  for (unsigned item = 0; item < item_count; ++item) {
    if (size - cursor < 4) return false;
    const uint32_t flags = read_le32(record + cursor);
    const unsigned length = flags & R4_ITEM_LENGTH_MASK;
    const bool folder = (flags >> 28) == 1;
    const size_t available = size - cursor - 4;
    const size_t payload = folder ? available : (size_t)length * 4;
    if (payload > available) return false;
    const unsigned char *name = record + cursor + 4;
    const size_t name_size = string_size(name, payload);
    if (!name_size) return false;
    const unsigned char *note = name + name_size;
    const size_t note_size = string_size(note, payload - name_size);
    const size_t strings = align4(name_size + note_size);
    if (!note_size || strings > payload) return false;
    if (folder) {
      if (folder_children || length > item_count - item - 1) return false;
      folder_children = length;
      ungrouped_folder = 0;
      if (label_folders) {
        if (!append_folder(output, flags, name, name_size, note, note_size, checksum))
          return false;
      } else {
        if (output->folders >= DRASTIC_CHEAT_FOLDER_LIMIT ||
            !append(output, record + cursor, 4 + strings)) return false;
        ++output->folders;
      }
      cursor += 4 + strings;
      continue;
    }

    if (payload - strings < 4) return false;
    const uint32_t words = read_le32(name + strings);
    if (!words || (words & 1) || words > (payload - strings - 4) / 4)
      return false;
    if (output->cheats >= DRASTIC_CHEAT_LIMIT) return false;
    if (folder_children) {
      --folder_children;
    } else if (label_folders) {
      if (!ungrouped_folder) {
        ungrouped_folder = output->size;
        static const unsigned char empty[] = "";
        if (!append_folder(output, R4_FOLDER_FLAG, record, title,
                           empty, sizeof(empty), checksum)) return false;
      }
      uint32_t group_flags = read_le32(output->bytes + ungrouped_folder);
      write_le32(output->bytes + ungrouped_folder, group_flags + 1);
    }

    const size_t start = output->size;
    if (!append(output, record + cursor, 4 + payload)) return false;
    // Alternative ROM versions require explicit user selection.
    write_le32(output->bytes + start, flags & ~R4_ENABLED_FLAG);
    ++output->cheats;
    cursor += 4 + payload;
  }
  return !folder_children;
}

static unsigned find_records(FILE *source, uint32_t game_code, uint32_t crc,
                             uint32_t file_size, CheatRecord *records) {
  unsigned char entry[R4_INDEX_SIZE];
  uint32_t previous = 0;
  unsigned count = 0;
  for (unsigned i = 0; i < R4_MAX_INDEX_ROWS; ++i) {
    if (fread(entry, 1, sizeof(entry), source) != sizeof(entry)) break;
    const uint32_t offset = read_le32(entry + 8);
    if (read_le32(entry + 12) || offset > file_size || (offset & 3)) break;
    if (!offset) {
      const long index_end = ftell(source);
      if (index_end < 0 || (count && records[0].offset < (uint32_t)index_end)) break;
      if (count && !records[count - 1].end) records[count - 1].end = file_size;
      return count;
    }
    if (offset < previous) break;
    previous = offset;
    if (count && !records[count - 1].end && offset > records[count - 1].offset)
      records[count - 1].end = offset;
    if (read_le32(entry) != game_code) continue;
    const uint32_t checksum = read_le32(entry + 4);
    if (count && records[count - 1].offset == offset) {
      if (checksum == crc) records[count - 1].checksum = crc;
      continue;
    }
    if (count == R4_MAX_VARIANTS) break;
    records[count++] = (CheatRecord){checksum, offset, 0};
  }
  return 0;
}

void drastic_prepare_cheat_database(const char *rom, const char *database) {
  free(game_database.bytes);
  game_database = (GameDatabase){0};
  variant_count = 0;
  if (!database) return;
  unsigned char header[512];
  FILE *source = fopen(rom, "rb");
  if (!source) return;
  const bool read_header = fread(header, 1, sizeof(header), source) == sizeof(header);
  fclose(source);
  if (!read_header) return;

  const uint32_t game_code = read_le32(header + 12);
  const uint32_t crc = ~(uint32_t)crc32(0, header, sizeof(header));
  source = fopen(database, "rb");
  if (!source) {
    woplay_core_log(3, "cheats", "DraStic could not open usrcheat.dat");
    return;
  }

  unsigned char db_header[R4_HEADER_SIZE];
  long file_size = -1;
  CheatRecord records[R4_MAX_VARIANTS];
  unsigned count = 0;
  if (!fseek(source, 0, SEEK_END)) file_size = ftell(source);
  if (file_size >= R4_RECORD_OFFSET && (unsigned long)file_size <= UINT32_MAX &&
      !fseek(source, 0, SEEK_SET) &&
      fread(db_header, 1, sizeof(db_header), source) == sizeof(db_header) &&
      !memcmp(db_header, "R4 CheatCode", 12))
    count = find_records(source, game_code, crc, (uint32_t)file_size, records);

  unsigned exact = 0;
  for (unsigned i = 0; i < count; ++i) exact += records[i].checksum == crc;
  if (!count || exact == 1) {
    fclose(source);
    return;
  }

  // Present matching alternatives through the native R4 loader using this
  // ROM's current header CRC. The shared database stays read-only.
  GameDatabase output = {.bytes = malloc(R4_MAX_DATABASE_SIZE)};
  if (output.bytes) {
    const unsigned char game_title[] = "WoPlay";
    const size_t flags_offset = R4_RECORD_OFFSET + align4(sizeof(game_title));
    output.size = flags_offset + R4_RECORD_HEADER_SIZE;
    memset(output.bytes, 0, output.size);
    memcpy(output.bytes, db_header, sizeof(db_header));
    memcpy(output.bytes + R4_RECORD_OFFSET, game_title, sizeof(game_title));
    write_le32(output.bytes + R4_HEADER_SIZE, game_code);
    write_le32(output.bytes + R4_HEADER_SIZE + 4, crc);
    write_le32(output.bytes + R4_HEADER_SIZE + 8, R4_RECORD_OFFSET);
    const bool multiple = (exact ? exact : count) > 1;
    for (unsigned i = 0; i < count; ++i) {
      const CheatRecord record = records[i];
      if (exact && record.checksum != crc) continue;
      const uint32_t size = record.end - record.offset;
      if (!size || size > R4_MAX_DATABASE_SIZE ||
          fseek(source, record.offset, SEEK_SET)) continue;
      unsigned char *bytes = malloc(size);
      if (!bytes) break;
      const GameDatabase previous = output;
      if (fread(bytes, 1, size, source) == size &&
          append_record(&output, bytes, size, record.checksum, multiple) &&
          output.cheats > previous.cheats) {
        variant_ends[variant_count++] = output.cheats;
      } else {
        output = previous;
      }
      free(bytes);
    }
    if (variant_count) {
      write_le32(output.bytes + flags_offset, output.cheats + output.folders);
      game_database = output;
      char message[112];
      snprintf(message, sizeof(message),
               "DraStic prepared %u R4 cheat(s) in %u ROM version(s)",
               output.cheats, variant_count);
      woplay_core_log(2, "cheats", message);
    } else {
      free(output.bytes);
      woplay_core_log(3, "cheats", "DraStic could not parse matching usrcheat.dat records");
    }
  }
  fclose(source);
}

FILE *drastic_open_game_cheat_database(const char *path, const char *mode) {
  if (!game_database.bytes || !drastic_cheat_database_path(path) ||
      !mode || mode[0] != 'r' || strpbrk(mode, "wa+")) return NULL;
  return fmemopen(game_database.bytes, game_database.size, "rb");
}

int drastic_cheat_version(unsigned index) {
  for (unsigned version = 0; version < variant_count; ++version)
    if (index < variant_ends[version]) return (int)version;
  return -1;
}
#endif
