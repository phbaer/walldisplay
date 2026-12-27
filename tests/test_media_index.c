#include "walldisplay/media_index.h"

#include <assert.h>
#include <string.h>

static bool parse(const char *json, size_t total, media_index_t *index) {
    cJSON *value = cJSON_Parse(json);
    const bool valid = media_index_parse(value, total, index);
    cJSON_Delete(value);
    return valid;
}

int main(void) {
    media_index_t index;
    assert(parse("[[\"#\",0],[\"A\",7],[\"\xe2\x80\xa6\",19]]", 20, &index));
    assert(index.count == 3 && strcmp(index.entries[1].label, "A") == 0);
    assert(index.entries[2].offset == 19 && strcmp(index.entries[2].label, "\xe2\x80\xa6") == 0);

    /* An index that cannot be trusted is dropped as a whole. */
    static const char *const invalid[] = {
        "[]", "{}", "[1]", "[[\"A\"]]", "[[1,0]]", "[[\"\",0]]", "[[\"ABCDE\",0]]", "[[\"A\",-1]]",
        "[[\"A\",20]]", "[[\"A\",0],[\"B\",0]]", "[[\"A\",5],[\"B\",4]]", "[[\"A\",0],[\"B\",\"1\"]]",
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i)
        assert(!parse(invalid[i], 20, &index) && index.count == 0);
    assert(!media_index_parse(NULL, 20, &index) && index.count == 0);

    char many[512] = "[";
    for (int i = 0; i <= MEDIA_INDEX_MAX; ++i) {
        char pair[16];
        strcat(many, i ? "," : "");
        pair[0] = '\0';
        strcat(pair, "[\"A\",");
        const char digits[] = {(char)('0' + i / 10), (char)('0' + i % 10), ']', '\0'};
        strcat(pair, i < 10 ? digits + 1 : digits);
        strcat(many, pair);
    }
    strcat(many, "]");
    assert(!parse(many, 100, &index) && index.count == 0);

    assert(media_index_hit(3, -50, 10, 13) == 0);
    assert(media_index_hit(3, 10, 10, 13) == 0);
    assert(media_index_hit(3, 23, 10, 13) == 1);
    assert(media_index_hit(3, 48, 10, 13) == 2);
    assert(media_index_hit(3, 900, 10, 13) == 2);
    return 0;
}
