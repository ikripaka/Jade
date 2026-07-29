// Build a small, valid Doom 1 IWAD for the Jade proof-of-concept.
//
// This tool copies user-supplied game data; it does not download, bundle, or
// redistribute an IWAD.  It retains global resources plus E1M1 and removes
// demo recordings, music, and all other map lumps.  The resulting file is an
// input to the local firmware build, not a repository artifact.

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint32_t offset;
    uint32_t size;
    char name[9];
    bool keep;
    uint32_t new_offset;
} lump_t;

typedef struct {
    char names[64][9];
    size_t count;
} name_set_t;

static uint32_t read_le32(const uint8_t bytes[4])
{
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) | ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

static bool read_exact(FILE* file, void* buffer, size_t size)
{
    return fread(buffer, 1, size, file) == size;
}

static bool write_exact(FILE* file, const void* buffer, size_t size)
{
    return fwrite(buffer, 1, size, file) == size;
}

static void write_le32(uint8_t bytes[4], uint32_t value)
{
    bytes[0] = (uint8_t)value;
    bytes[1] = (uint8_t)(value >> 8);
    bytes[2] = (uint8_t)(value >> 16);
    bytes[3] = (uint8_t)(value >> 24);
}

static bool is_map_marker(const char* name)
{
    return strlen(name) == 4 && name[0] == 'E' && name[1] >= '1' && name[1] <= '4' && name[2] == 'M'
        && name[3] >= '1' && name[3] <= '9';
}

static bool is_music_or_demo(const char* name)
{
    // Jade starts Doom with -nosound -nomusic, so neither the MUS tracks nor
    // the digital / PC-speaker sound lumps need flash space.
    return strncmp(name, "D_", 2) == 0 || strncmp(name, "DS", 2) == 0 || strncmp(name, "DP", 2) == 0
        || strncmp(name, "DEMO", 4) == 0 || strcmp(name, "GENMIDI") == 0;
}

static void name_set_add(name_set_t* set, const char* name)
{
    for (size_t i = 0; i < set->count; ++i) {
        if (strncmp(set->names[i], name, 8) == 0) return;
    }
    if (set->count < sizeof(set->names) / sizeof(set->names[0])) {
        memcpy(set->names[set->count], name, 8);
        set->names[set->count][8] = '\0';
        ++set->count;
    }
}

static bool name_set_contains(const name_set_t* set, const char* name)
{
    for (size_t i = 0; i < set->count; ++i) {
        if (strncmp(set->names[i], name, 8) == 0) return true;
    }
    return false;
}

static bool is_required_sprite(const char* name)
{
    static const char* const needed[] = {
        // Player weapons and their visible projectiles / impact effects.
        "CHGG", "CHGF", "PISG", "PISF", "PUNG", "SHTG", "SHTF", "MISL", "MISG", "MISF", "BAL1", "PUFF", "BLUD",
        "TFOG", "IFOG", "BEXP",
        // E1M1 enemies, corpses, props, pickups, and level decoration.
        "TROO", "POSS", "SPOS", "PLAY", "POL5", "CAND", "CBRA", "COLU", "TRED", "SHOT", "MGUN", "LAUN", "CLIP",
        "SHEL", "ROCK", "STIM", "MEDI", "ARM1", "ARM2", "BAR1", "BPAK", "AMMO", "SBOX", "BKEY", "BON1", "SOUL", "BON2",
    };

    for (size_t i = 0; i < sizeof(needed) / sizeof(needed[0]); ++i) {
        if (strncmp(name, needed[i], 4) == 0) return true;
    }
    return false;
}

static void usage(const char* program)
{
    fprintf(stderr, "Usage: %s INPUT_DOOM1.WAD OUTPUT_DOOM1_JADE.WAD\n", program);
}

static void print_e1m1_thing_types(FILE* input, const lump_t* lumps, uint32_t num_lumps)
{
    for (uint32_t i = 0; i + 1 < num_lumps; ++i) {
        if (strcmp(lumps[i].name, "E1M1") != 0 || strcmp(lumps[i + 1].name, "THINGS") != 0) continue;

        bool types[65536] = { false };
        if (fseek(input, (long)lumps[i + 1].offset, SEEK_SET) != 0) return;
        for (uint32_t offset = 0; offset + 10 <= lumps[i + 1].size; offset += 10) {
            uint8_t thing[10];
            if (!read_exact(input, thing, sizeof(thing))) return;
            types[(uint16_t)thing[6] | ((uint16_t)thing[7] << 8)] = true;
        }

        printf("E1M1 thing types:");
        for (unsigned int type = 0; type < 65536; ++type) {
            if (types[type]) printf(" %u", type);
        }
        printf(".\n");
        return;
    }
}

static void print_sprite_groups(const lump_t* lumps, uint32_t num_lumps)
{
    struct sprite_group {
        char name[5];
        uint32_t size;
    } groups[128] = { 0 };
    uint32_t group_count = 0;
    bool in_sprites = false;

    for (uint32_t i = 0; i < num_lumps; ++i) {
        if (strcmp(lumps[i].name, "S_START") == 0) {
            in_sprites = true;
            continue;
        }
        if (strcmp(lumps[i].name, "S_END") == 0) break;
        if (!in_sprites || strlen(lumps[i].name) < 4) continue;

        uint32_t group;
        for (group = 0; group < group_count; ++group) {
            if (strncmp(groups[group].name, lumps[i].name, 4) == 0) break;
        }
        if (group == group_count && group_count < sizeof(groups) / sizeof(groups[0])) {
            memcpy(groups[group].name, lumps[i].name, 4);
            ++group_count;
        }
        if (group < group_count) groups[group].size += lumps[i].size;
    }

    printf("Sprite groups:");
    for (uint32_t group = 0; group < group_count; ++group) {
        printf(" %s=%.0fK", groups[group].name, (double)groups[group].size / 1024.0);
    }
    printf(".\n");
}

static void collect_e1m1_flats(FILE* input, const lump_t* lumps, uint32_t num_lumps, name_set_t* flats)
{
    for (uint32_t i = 0; i < num_lumps; ++i) {
        if (strcmp(lumps[i].name, "E1M1") != 0) continue;

        for (++i; i < num_lumps && !is_map_marker(lumps[i].name); ++i) {
            if (strcmp(lumps[i].name, "SECTORS") != 0) continue;
            if (fseek(input, (long)lumps[i].offset, SEEK_SET) != 0) return;
            for (uint32_t offset = 0; offset + 26 <= lumps[i].size; offset += 26) {
                uint8_t sector[26];
                if (!read_exact(input, sector, sizeof(sector))) return;
                char floor[9] = { 0 };
                char ceiling[9] = { 0 };
                memcpy(floor, sector + 4, 8);
                memcpy(ceiling, sector + 12, 8);
                name_set_add(flats, floor);
                name_set_add(flats, ceiling);
            }
            return;
        }
    }
}

int main(int argc, char** argv)
{
    if (argc != 3) {
        usage(argv[0]);
        return 2;
    }

    FILE* const input = fopen(argv[1], "rb");
    if (!input) {
        fprintf(stderr, "Cannot read %s: %s\n", argv[1], strerror(errno));
        return 1;
    }

    uint8_t header[12];
    if (!read_exact(input, header, sizeof(header)) || memcmp(header, "IWAD", 4) != 0) {
        fprintf(stderr, "%s is not an IWAD\n", argv[1]);
        fclose(input);
        return 1;
    }

    if (fseek(input, 0, SEEK_END) != 0) {
        fprintf(stderr, "Cannot determine the size of %s\n", argv[1]);
        fclose(input);
        return 1;
    }
    const long input_size = ftell(input);
    if (input_size < (long)sizeof(header)) {
        fprintf(stderr, "%s is truncated\n", argv[1]);
        fclose(input);
        return 1;
    }

    const uint32_t num_lumps = read_le32(header + 4);
    const uint32_t directory_offset = read_le32(header + 8);
    const uint64_t directory_end = (uint64_t)directory_offset + (uint64_t)num_lumps * 16u;
    if (num_lumps == 0 || num_lumps > 100000 || directory_end > (uint64_t)input_size
        || fseek(input, (long)directory_offset, SEEK_SET) != 0) {
        fprintf(stderr, "%s has an invalid WAD directory\n", argv[1]);
        fclose(input);
        return 1;
    }

    lump_t* const lumps = calloc(num_lumps, sizeof(*lumps));
    if (!lumps) {
        fprintf(stderr, "Out of memory while reading %u lumps\n", num_lumps);
        fclose(input);
        return 1;
    }

    for (uint32_t i = 0; i < num_lumps; ++i) {
        uint8_t entry[16];
        if (!read_exact(input, entry, sizeof(entry))) {
            fprintf(stderr, "Truncated WAD directory\n");
            free(lumps);
            fclose(input);
            return 1;
        }
        lumps[i].offset = read_le32(entry);
        lumps[i].size = read_le32(entry + 4);
        memcpy(lumps[i].name, entry + 8, 8);
        lumps[i].name[8] = '\0';
        if ((uint64_t)lumps[i].offset + lumps[i].size > (uint64_t)input_size) {
            fprintf(stderr, "%s has a lump outside its file: %s\n", argv[1], lumps[i].name);
            free(lumps);
            fclose(input);
            return 1;
        }
    }

    print_e1m1_thing_types(input, lumps, num_lumps);
    print_sprite_groups(lumps, num_lumps);
    name_set_t e1m1_flats = { 0 };
    collect_e1m1_flats(input, lumps, num_lumps, &e1m1_flats);

    bool keeping_map = false;
    int map_lumps_left = 0;
    uint32_t kept_count = 0;
    uint32_t output_size = 12;
    uint32_t patch_bytes = 0;
    uint32_t sprite_bytes = 0;
    uint32_t flat_bytes = 0;
    uint32_t map_bytes = 0;
    uint32_t music_bytes = 0;
    uint32_t other_bytes = 0;
    bool found_e1m1 = false;
    enum { SECTION_OTHER, SECTION_PATCH, SECTION_SPRITE, SECTION_FLAT } section = SECTION_OTHER;

    for (uint32_t i = 0; i < num_lumps; ++i) {
        lump_t* const lump = &lumps[i];
        if (strcmp(lump->name, "P_START") == 0) section = SECTION_PATCH;
        if (strcmp(lump->name, "S_START") == 0) section = SECTION_SPRITE;
        if (strcmp(lump->name, "F_START") == 0) section = SECTION_FLAT;
        if (strcmp(lump->name, "P_START") == 0 || strcmp(lump->name, "P_END") == 0 || strcmp(lump->name, "S_START") == 0
            || strcmp(lump->name, "S_END") == 0 || strcmp(lump->name, "F_START") == 0 || strcmp(lump->name, "F_END") == 0) {
            lump->keep = true;
        } else if (is_map_marker(lump->name)) {
            keeping_map = strcmp(lump->name, "E1M1") == 0;
            found_e1m1 = found_e1m1 || keeping_map;
            map_lumps_left = 10; // standard Doom map block following marker
            lump->keep = keeping_map;
            map_bytes += lump->size;
        } else if (map_lumps_left > 0) {
            lump->keep = keeping_map;
            --map_lumps_left;
            map_bytes += lump->size;
        } else if (section == SECTION_SPRITE) {
            lump->keep = is_required_sprite(lump->name);
            sprite_bytes += lump->size;
        } else if (section == SECTION_FLAT) {
            lump->keep = name_set_contains(&e1m1_flats, lump->name);
            flat_bytes += lump->size;
        } else {
            lump->keep = !is_music_or_demo(lump->name);
            if (is_music_or_demo(lump->name)) {
                music_bytes += lump->size;
            } else if (section == SECTION_PATCH) {
                patch_bytes += lump->size;
            } else {
                other_bytes += lump->size;
            }
        }

        if (strcmp(lump->name, "P_END") == 0 || strcmp(lump->name, "S_END") == 0 || strcmp(lump->name, "F_END") == 0) {
            section = SECTION_OTHER;
        }

        if (lump->keep) {
            if (UINT32_MAX - output_size < lump->size) {
                fprintf(stderr, "Output WAD would exceed 4 GiB\n");
                free(lumps);
                fclose(input);
                return 1;
            }
            lump->new_offset = output_size;
            output_size += lump->size;
            ++kept_count;
        }
    }

    if (!found_e1m1) {
        fprintf(stderr, "%s has no E1M1 map; this tool only accepts a Doom 1 IWAD\n", argv[1]);
        free(lumps);
        fclose(input);
        return 1;
    }

    const uint32_t new_directory_offset = output_size;
    if (UINT32_MAX - output_size < kept_count * 16u) {
        fprintf(stderr, "Output WAD directory would exceed 4 GiB\n");
        free(lumps);
        fclose(input);
        return 1;
    }
    output_size += kept_count * 16u;

    FILE* const output = fopen(argv[2], "wb");
    if (!output) {
        fprintf(stderr, "Cannot write %s: %s\n", argv[2], strerror(errno));
        free(lumps);
        fclose(input);
        return 1;
    }

    uint8_t output_header[12];
    memcpy(output_header, "IWAD", 4);
    write_le32(output_header + 4, kept_count);
    write_le32(output_header + 8, new_directory_offset);
    if (!write_exact(output, output_header, sizeof(output_header))) {
        fprintf(stderr, "Cannot write WAD header\n");
        fclose(output);
        free(lumps);
        fclose(input);
        return 1;
    }

    uint8_t buffer[4096];
    for (uint32_t i = 0; i < num_lumps; ++i) {
        const lump_t* const lump = &lumps[i];
        if (!lump->keep || lump->size == 0) continue;

        if (fseek(input, (long)lump->offset, SEEK_SET) != 0) {
            fprintf(stderr, "Cannot seek to lump %s\n", lump->name);
            fclose(output);
            free(lumps);
            fclose(input);
            return 1;
        }
        uint32_t remaining = lump->size;
        while (remaining) {
            const size_t chunk = remaining < sizeof(buffer) ? remaining : sizeof(buffer);
            if (!read_exact(input, buffer, chunk) || !write_exact(output, buffer, chunk)) {
                fprintf(stderr, "Cannot copy lump %s\n", lump->name);
                fclose(output);
                free(lumps);
                fclose(input);
                return 1;
            }
            remaining -= (uint32_t)chunk;
        }
    }

    for (uint32_t i = 0; i < num_lumps; ++i) {
        const lump_t* const lump = &lumps[i];
        if (!lump->keep) continue;

        uint8_t entry[16] = { 0 };
        write_le32(entry, lump->new_offset);
        write_le32(entry + 4, lump->size);
        memcpy(entry + 8, lump->name, 8);
        if (!write_exact(output, entry, sizeof(entry))) {
            fprintf(stderr, "Cannot write WAD directory\n");
            fclose(output);
            free(lumps);
            fclose(input);
            return 1;
        }
    }

    if (fclose(output) != 0) {
        fprintf(stderr, "Cannot finalise %s: %s\n", argv[2], strerror(errno));
        free(lumps);
        fclose(input);
        return 1;
    }
    fclose(input);
    free(lumps);

    printf("Kept %u of %u lumps (E1M1 only; no music or demos).\n", kept_count, num_lumps);
    printf("Created %s: %u bytes (%.2f MiB).\n", argv[2], output_size, (double)output_size / (1024.0 * 1024.0));
    printf("Input resources: patches %.2f MiB, sprites %.2f MiB, flats %.2f MiB, maps %.2f MiB, music %.2f MiB, other %.2f MiB.\n",
        (double)patch_bytes / (1024.0 * 1024.0), (double)sprite_bytes / (1024.0 * 1024.0),
        (double)flat_bytes / (1024.0 * 1024.0), (double)map_bytes / (1024.0 * 1024.0),
        (double)music_bytes / (1024.0 * 1024.0), (double)other_bytes / (1024.0 * 1024.0));
    return 0;
}
