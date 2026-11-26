/* C API v4: decoded payloads for an engine (dmc_texture_decode,
 * dmc_effect_bank_*). Only bytes built here are used: no game data. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dmc_reader.h"

static void put_u16(uint8_t* b, size_t o, uint16_t v) {
    b[o] = (uint8_t)v;
    b[o + 1] = (uint8_t)(v >> 8);
}
static void put_u32(uint8_t* b, size_t o, uint32_t v) {
    for (int i = 0; i < 4; ++i) b[o + (size_t)i] = (uint8_t)(v >> (8 * i));
}
static void put_u64(uint8_t* b, size_t o, uint64_t v) {
    for (int i = 0; i < 8; ++i) b[o + (size_t)i] = (uint8_t)(v >> (8 * i));
}
static void put_f32(uint8_t* b, size_t o, float v) {
    uint32_t u;
    memcpy(&u, &v, sizeof u);
    put_u32(b, o, u);
}

/* An 8x8 DXT1 texture with 3 mips (8x8, 4x4, 2x2): 32 + 8 + 8 payload bytes,
 * each level's blocks filled with its own byte so levels can be told apart. */
static size_t make_dds_mips(uint8_t* b) {
    memset(b, 0, 128 + 48);
    memcpy(b, "DDS ", 4);
    put_u32(b, 4, 124);
    put_u32(b, 8, 0x000A1007u); /* caps, height, width, pixelformat, mipmapcount, linearsize */
    put_u32(b, 12, 8);
    put_u32(b, 16, 8);
    put_u32(b, 20, 32);
    put_u32(b, 28, 3);
    put_u32(b, 76, 32);
    put_u32(b, 80, 4);
    memcpy(b + 84, "DXT1", 4);
    put_u32(b, 108, 0x00401008u);
    memset(b + 128, 0xA0, 32);
    memset(b + 160, 0xB1, 8);
    memset(b + 168, 0xC2, 8);
    return 128 + 48;
}

/* The 0x70-byte texture descriptor the game puts in front of a DDS. */
static size_t make_wrapped(uint8_t* b, const uint8_t* dds, size_t dds_size) {
    memset(b, 0, 0x70);
    put_u64(b, 0x00, 0);
    put_u16(b, 0x10, 8);
    put_u16(b, 0x12, 8);
    put_u64(b, 0x20, 0x40);
    put_u32(b, 0x64, (uint32_t)dds_size);
    put_u64(b, 0x68, 8);
    memcpy(b + 0x70, dds, dds_size);
    return 0x70 + dds_size;
}

/* A PNST of `count` slots: header (magic, count, offsets), then the slots. */
static size_t make_pnst(uint8_t* out, const uint8_t* const* slots, const size_t* sizes, size_t count) {
    size_t at = 8 + 4 * count;
    memcpy(out, "PNST", 4);
    put_u32(out, 4, (uint32_t)count);
    for (size_t i = 0; i < count; ++i) {
        /* An empty slot has offset 0: the reader's empty-capacity marker. */
        put_u32(out, 8 + 4 * i, sizes[i] == 0 ? 0u : (uint32_t)at);
        if (sizes[i] != 0) memcpy(out + at, slots[i], sizes[i]);
        at += sizes[i];
    }
    return at;
}

/* One zlib stream made of a single stored (uncompressed) deflate block. */
static size_t make_zlib_stored(uint8_t* out, const uint8_t* data, size_t size) {
    uint32_t a = 1, b = 0;
    out[0] = 0x78; out[1] = 0x01;
    out[2] = 0x01;                               /* BFINAL, stored */
    put_u16(out, 3, (uint16_t)size);
    put_u16(out, 5, (uint16_t)~size);
    memcpy(out + 7, data, size);
    for (size_t i = 0; i < size; ++i) { a = (a + data[i]) % 65521u; b = (b + a) % 65521u; }
    {
        const uint32_t adler = (b << 16) | a;
        out[7 + size] = (uint8_t)(adler >> 24); out[8 + size] = (uint8_t)(adler >> 16);
        out[9 + size] = (uint8_t)(adler >> 8); out[10 + size] = (uint8_t)adler;
    }
    return 11 + size;
}

/* A PAC of `count` slots, 16-byte aligned starts. */
static size_t make_pac(uint8_t* out, const uint8_t* const* slots, const size_t* sizes, size_t count) {
    size_t at = (8 + 4 * count + 15) & ~(size_t)15;
    memset(out, 0, at);
    memcpy(out, "PAC\0", 4);
    put_u32(out, 4, (uint32_t)count);
    for (size_t i = 0; i < count; ++i) {
        put_u32(out, 8 + 4 * i, (uint32_t)at);
        memcpy(out + at, slots[i], sizes[i]);
        at += sizes[i];
        while (at % 16) out[at++] = 0;
    }
    return at;
}

static uint8_t g_wrapped[0x70 + 176];
static size_t g_wrapped_size;

/* A bank with one record of each registered kind, an unregistered X, an M
 * with its companion, and an empty capacity slot at the end. */
static size_t make_bank(uint8_t* out) {
    static uint8_t a[26], e[0x90], v[4 + 2 * 0x2C], g[0x5A], p[0x100], m[8], mc[16], x[4];
    static uint8_t inner[4096];
    uint8_t dds[176];

    const size_t dds_size = make_dds_mips(dds);
    g_wrapped_size = make_wrapped(g_wrapped, dds, dds_size);

    memset(a, 0, sizeof a);
    a[0] = 1; a[1] = 1; a[2] = 4; a[3] = 1; a[4] = 1; a[5] = 0;  /* texture 1, 4 ticks, 2 frames, loop */
    put_u16(a, 6, 0); put_u16(a, 8, 0); put_u16(a, 10, 4); put_u16(a, 12, 4);
    put_u16(a, 16, 4); put_u16(a, 18, 0); put_u16(a, 20, 4); put_u16(a, 22, 4);

    memset(e, 0, sizeof e);
    e[1] = 2;                      /* mode */
    put_u16(e, 0x04, 1);           /* texture T 1 */
    e[0x06] = 1;                   /* animation gate */
    put_u16(e, 0x08, 2);           /* animation A 2 */
    put_u16(e, 0x0C, 1); put_u16(e, 0x0E, 2); put_u16(e, 0x10, 3); put_u16(e, 0x12, 4);
    put_u32(e, 0x80, 30);          /* lifetime */
    e[0x84] = 0;

    memset(v, 0, sizeof v);
    put_u16(v, 0, 2);
    v[4 + 0x00] = 1; put_u16(v, 4 + 0x02, 3); put_u16(v, 4 + 0x04, 5);           /* E 3 at +5 */
    put_f32(v, 4 + 0x08, 1.5f); put_f32(v, 4 + 0x20, 1.0f); put_f32(v, 4 + 0x24, 1.0f); put_f32(v, 4 + 0x28, 1.0f);
    v[4 + 0x2C] = 2; put_u16(v, 4 + 0x2C + 0x02, 5);                             /* G 5 */
    put_f32(v, 4 + 0x2C + 0x14, 90.0f);
    put_f32(v, 4 + 0x2C + 0x20, 2.0f); put_f32(v, 4 + 0x2C + 0x24, 2.0f); put_f32(v, 4 + 0x2C + 0x28, 2.0f);

    memset(g, 0, sizeof g);
    g[0x01] = 4; put_u16(g, 0x02, 9); put_u32(g, 0x18, 100); g[0x30] = 1;
    put_f32(g, 0x38, 0.25f); put_u16(g, 0x40, 12); g[0x59] = 7;

    memset(p, 0, sizeof p);
    put_u32(p, 0, 2);              /* version */
    put_u32(p, 0x10, 0x10);        /* root at 0x20 */
    put_u32(p, 0x14, 0x20);        /* list at 0x30 */
    put_u32(p, 0x18, 0x40);        /* target 0 at 0x50 */
    put_u32(p, 0x1C, 0x50);        /* target 1 at 0x60 */
    p[0x21] = 3;                   /* subtype */
    put_u16(p, 0x20 + 0xC0, 2);    /* two targets */

    memset(m, 0x11, sizeof m);
    memset(mc, 0x22, sizeof mc);
    memset(x, 0x33, sizeof x);

    {
        const uint8_t* slots[] = {g_wrapped, a, e, v, g, p, m, mc, x, NULL};
        const size_t sizes[] = {g_wrapped_size, sizeof a, sizeof e, sizeof v, sizeof g, sizeof p,
                                sizeof m, sizeof mc, sizeof x, 0};
        const size_t inner_size = make_pnst(inner, slots, sizes, 10);
        static const char manifest[] = "T 1 A 2 E 3 V 4 G 5 P 6 M 7 X 9 # End";
        const uint8_t* outer_slots[] = {(const uint8_t*)manifest, inner};
        const size_t outer_sizes[] = {sizeof manifest - 1, inner_size};
        return make_pnst(out, outer_slots, outer_sizes, 2);
    }
}

static void check_mips(const dmc_texture* t, int wrapped) {
    assert(t != NULL);
    assert(t->width == 8 && t->height == 8 && t->mip_count == 3);
    assert(t->format == DMC_PIXELS_BC1 && t->block_bytes == 8);
    assert(t->wrapped == (uint8_t)wrapped && t->srgb == 0 && t->premultiplied == 0);
    assert(t->size == 48 && t->bytes != NULL && t->levels != NULL);
    assert(t->levels[0].width == 8 && t->levels[0].height == 8);
    assert(t->levels[0].row_bytes == 16 && t->levels[0].block_rows == 2);
    assert(t->levels[0].offset == 0 && t->levels[0].size == 32);
    assert(t->levels[1].width == 4 && t->levels[1].height == 4 && t->levels[1].offset == 32 && t->levels[1].size == 8);
    assert(t->levels[2].width == 2 && t->levels[2].height == 2 && t->levels[2].offset == 40 && t->levels[2].size == 8);
    assert(t->levels[2].row_bytes == 8 && t->levels[2].block_rows == 1);
    assert(t->bytes[0] == 0xA0 && t->bytes[31] == 0xA0 && t->bytes[32] == 0xB1 && t->bytes[40] == 0xC2);
}

int main(void) {
    assert(dmc_api_version() == DMC_API_VERSION && DMC_API_VERSION >= 4);

    /* A plain DDS: block levels exactly as stored, never re-encoded. */
    uint8_t dds[176];
    const size_t dds_size = make_dds_mips(dds);
    {
        char* error = NULL;
        uint8_t* copy = malloc(dds_size);
        memcpy(copy, dds, dds_size);
        dmc_texture* t = dmc_texture_decode(copy, dds_size, &error);
        free(copy); /* the result keeps no pointer into the input */
        assert(error == NULL);
        check_mips(t, 0);
        dmc_texture_free(t);
    }

    /* A wrapped texture (TEX slot framing): the descriptor's declared size must be exact. */
    {
        uint8_t wrapped[0x70 + 176];
        const size_t wrapped_size = make_wrapped(wrapped, dds, dds_size);
        dmc_texture* t = dmc_texture_decode(wrapped, wrapped_size, NULL);
        check_mips(t, 1);
        dmc_texture_free(t);

        char* error = NULL;
        put_u32(wrapped, 0x64, (uint32_t)dds_size - 8);  /* declares less than follows */
        assert(dmc_texture_decode(wrapped, wrapped_size, &error) == NULL && error != NULL);
        dmc_string_free(error);
    }

    /* Rejections say why; a truncated mip chain is not returned short. */
    {
        char* error = NULL;
        assert(dmc_texture_decode(NULL, 0, &error) == NULL && error != NULL);
        dmc_string_free(error);
        error = NULL;
        assert(dmc_texture_decode(dds, dds_size - 1, &error) == NULL && error != NULL);
        dmc_string_free(error);
        error = NULL;
        const uint8_t text[] = "not a texture at all";
        assert(dmc_texture_decode(text, sizeof text, &error) == NULL && error != NULL);
        assert(strstr(error, "wrapped") != NULL);
        dmc_string_free(error);
        dmc_texture_free(NULL);
    }

    /* The effect bank. */
    static uint8_t bank_bytes[8192];
    const size_t bank_size = make_bank(bank_bytes);
    uint8_t* bank_copy = malloc(bank_size);
    memcpy(bank_copy, bank_bytes, bank_size);
    char* error = NULL;
    dmc_effect_bank* bank = dmc_effect_bank_parse(bank_copy, bank_size, &error);
    assert(bank != NULL && error == NULL);
    free(bank_copy); /* the bank owns its copy */

    assert(dmc_effect_bank_count(bank) == 8);
    {
        static const char kinds[] = "TAEVGPMX";
        static const uint16_t ids[] = {1, 2, 3, 4, 5, 6, 7, 9};
        for (size_t i = 0; i < 8; ++i) {
            dmc_effect_record r;
            assert(dmc_effect_bank_record(bank, i, &r));
            assert(r.kind == kinds[i] && r.id == ids[i]);
            assert(r.registered == (kinds[i] == 'X' ? 0 : 1));
            /* The span is the record's bytes inside the bank given to parse. */
            assert(r.length > 0 && r.offset + r.length <= bank_size);
            if (kinds[i] == 'M') {
                assert(r.slot == 6 && r.companion_length == 16);
                assert(bank_bytes[r.companion_offset] == 0x22 && bank_bytes[r.offset] == 0x11);
            } else {
                assert(r.companion_length == 0);
            }
            if (kinds[i] == 'X') assert(r.slot == 8 && bank_bytes[r.offset] == 0x33);
        }
        dmc_effect_record r;
        assert(!dmc_effect_bank_record(bank, 8, &r) && r.kind == 0 && r.length == 0);
    }

    size_t index = 99;
    assert(dmc_effect_bank_find(bank, 'G', 5, &index) && index == 4);
    assert(!dmc_effect_bank_find(bank, 'G', 6, &index));

    /* T: the record's texture, same levels as the file. */
    {
        dmc_texture* t = dmc_effect_texture(bank, 0, NULL);
        check_mips(t, 1);
        dmc_texture_free(t);
        char* why = NULL;
        assert(dmc_effect_texture(bank, 1, &why) == NULL && why != NULL);
        dmc_string_free(why);
    }

    /* A: frames in texture pixels. */
    {
        dmc_effect_sprite* s = dmc_effect_sprite_get(bank, 1);
        assert(s != NULL && s->texture == 1 && s->frame_time == 4 && s->loop == 1 && s->loop_frame == 0);
        assert(s->frame_count == 2);
        assert(s->frames[0].x == 0 && s->frames[0].w == 4 && s->frames[1].x == 4 && s->frames[1].h == 4);
        dmc_effect_sprite_free(s);
        assert(dmc_effect_sprite_get(bank, 0) == NULL);
    }

    /* E: the sprite effect. */
    {
        dmc_effect_sprite_desc d;
        assert(dmc_effect_sprite_desc_get(bank, 2, &d));
        assert(d.mode == 2 && d.texture == 1 && d.animation_gate == 1 && d.animation == 2);
        assert(d.rectangle.x == 1 && d.rectangle.y == 2 && d.rectangle.w == 3 && d.rectangle.h == 4);
        assert(d.lifetime_known == 1 && d.lifetime_ticks == 30 && d.held_by_parent == 0);
        assert(!dmc_effect_sprite_desc_get(bank, 1, &d) && d.mode == 0);
    }

    /* V: children with their transforms. */
    {
        dmc_effect_composite* c = dmc_effect_composite_get(bank, 3);
        assert(c != NULL && c->count == 2);
        assert(c->children[0].kind == 1 && c->children[0].id == 3 && c->children[0].activation_offset == 5);
        assert(c->children[0].translation[0] == 1.5f && c->children[0].scale[2] == 1.0f);
        assert(c->children[1].kind == 2 && c->children[1].id == 5);
        assert(c->children[1].rotation_degrees[0] == 90.0f && c->children[1].scale[0] == 2.0f);
        dmc_effect_composite_free(c);
    }

    /* G: fields by their record offsets. */
    {
        dmc_effect_generator gen;
        assert(dmc_effect_generator_get(bank, 4, &gen));
        assert(gen.mode == 4 && gen.c_id == 9 && gen.value_18 == 100 && gen.mode_30 == 1);
        assert(gen.value_38 == 0.25f && gen.steps_40 == 12 && gen.value_59 == 7);
    }

    /* P: root and targets as offsets into the record. */
    {
        dmc_effect_particles* p = dmc_effect_particles_get(bank, 5);
        assert(p != NULL && p->version == 2 && p->subtype == 3);
        assert(p->root_offset == 0x20 && p->list_offset == 0x30);
        assert(p->target_count == 2 && p->target_offsets[0] == 0x50 && p->target_offsets[1] == 0x60);
        dmc_effect_particles_free(p);
        assert(dmc_effect_particles_get(bank, 4) == NULL);
    }

    /* Views past the end or on a NULL bank fail cleanly. */
    assert(dmc_effect_sprite_get(bank, 100) == NULL);
    assert(dmc_effect_composite_get(NULL, 0) == NULL);
    assert(dmc_effect_bank_count(NULL) == 0);
    dmc_effect_bank_free(bank);
    dmc_effect_bank_free(NULL);

    /* An archive whose slots are stored zlib-compressed: the Reader parses
     * the archive it inflates, so dmc_child_meta's span is not in the file's
     * bytes; dmc_child_texture / dmc_child_effect_bank read the Reader's copy. */
    {
        static uint8_t z_dds[16 + 176], z_bank[16 + 8192], pac[16384], nested[16384];
        const size_t z_dds_size = make_zlib_stored(z_dds, dds, dds_size);
        const size_t z_bank_size = make_zlib_stored(z_bank, bank_bytes, bank_size);
        const uint8_t* slots[] = {z_dds, z_bank};
        const size_t sizes[] = {z_dds_size, z_bank_size};
        const size_t pac_size = make_pac(pac, slots, sizes, 2);

        uint8_t* file = malloc(pac_size);
        memcpy(file, pac, pac_size);
        dmc_session* archive = dmc_open_source("zipped.pac", file, pac_size);
        free(file); /* the session keeps the bytes its spans refer to */
        assert(archive != NULL && dmc_child_count(archive) == 2);

        dmc_slot_meta meta;
        assert(dmc_child_meta(archive, 1, &meta));
        assert(meta.bounds_valid == 1 && meta.length == bank_size);
        /* The span is in the inflated archive: the same range of the file
         * itself is not the bank (it is still inside slot 0's stream). */
        assert(meta.offset + 4 <= pac_size && memcmp(pac + meta.offset, "PNST", 4) != 0);
        dmc_string_free(meta.family);

        dmc_texture* t = dmc_child_texture(archive, 0, NULL);
        check_mips(t, 0);
        dmc_texture_free(t);
        dmc_effect_bank* b = dmc_child_effect_bank(archive, 1, NULL);
        assert(b != NULL && dmc_effect_bank_count(b) == 8);
        dmc_effect_bank_free(b);

        char* why = NULL;
        assert(dmc_child_texture(archive, 1, &why) == NULL && why != NULL);
        dmc_string_free(why);
        why = NULL;
        assert(dmc_child_texture(archive, 7, &why) == NULL && why != NULL);
        dmc_string_free(why);

        /* A child archive opened from it keeps reading the Reader's bytes. */
        {
            const uint8_t* outer_slots[] = {pac};
            const size_t outer_sizes[] = {pac_size};
            const size_t nested_size = make_pac(nested, outer_slots, outer_sizes, 1);
            dmc_session* outer = dmc_open_source("outer.pac", nested, nested_size);
            assert(outer != NULL && dmc_child_count(outer) == 1);
            dmc_session* inner = dmc_open_child(outer, 0);
            dmc_close(outer); /* the child shares the buffer, not the session */
            assert(inner != NULL && dmc_child_count(inner) == 2);
            dmc_texture* nt = dmc_child_texture(inner, 0, NULL);
            check_mips(nt, 0);
            dmc_texture_free(nt);
            dmc_effect_bank* nb = dmc_child_effect_bank(inner, 1, NULL);
            assert(nb != NULL && dmc_effect_bank_count(nb) == 8);
            dmc_effect_bank_free(nb);
            dmc_close(inner);
        }
        dmc_close(archive);
    }

    /* Not a bank. */
    {
        char* why = NULL;
        assert(dmc_effect_bank_parse(dds, dds_size, &why) == NULL && why != NULL);
        dmc_string_free(why);
    }

    printf("c_api_payload: ok\n");
    return 0;
}
