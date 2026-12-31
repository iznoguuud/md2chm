/* Full-text index: the words of every topic and the $FIftiMain file made of them. */
#ifndef FTS_H
#define FTS_H

#include "charset.h"

#define WORD_MAX 99                             /* longest word the format can hold */

typedef struct {
    uint32_t hash;
    uint32_t at;                                /* offset of the key in WordList.text */
    uint32_t pos;                               /* index of the word in the topic */
    uint8_t len;                                /* key length: the word and one context byte */
} WordRef;

/* The words of one topic in reading order. */
typedef struct {
    Buf text;
    WordRef *refs;
    uint32_t count, cap;
    /* the word being read */
    uint8_t word[WORD_MAX + 1];
    int len, digit_first;
    uint8_t held;                               /* period of a number that is not yet known to go on */
} WordList;

/* Feeds one character. in_title marks the words of the topic's title. */
void words_char(WordList *w, const Charset *cs, uint32_t cp, int in_title);
void words_break(WordList *w, int in_title);
void words_free(WordList *w);

/* Builds $FIftiMain from the topics' lists, whose order is that of #TOPICS. */
void fts_build(Buf *out, const Charset *cs, WordList *const *topics, uint32_t topic_count, int workers);

#endif
