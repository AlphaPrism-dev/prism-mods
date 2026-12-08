/* Auto-generated 1:1 port of voxivoid/recipe-lab-sony-pmca Recipes.java (76 recipes). */
#ifndef RECIPE_LAB_DATA_H
#define RECIPE_LAB_DATA_H
#include <stdint.h>

#define RL_NUM_GROUPS  12u
#define RL_NUM_RECIPES 77u

typedef struct {
    uint8_t  group;
    uint8_t  style;      /* 1..12, 14 */
    int8_t   sat;        /* -3..+3 */
    int8_t   con;        /* -3..+3 */
    int8_t   sharp;      /* -3..+3 */
    uint8_t  wb_mode;    /* 0=keep, 1=AWB, 14=Kelvin */
    uint8_t  kelvin100;  /* kelvin / 100 (25..99), or 0 */
    int8_t   ab;         /* -7..+7 (amber +) */
    int8_t   gm;         /* -7..+7 (green + in Recipes.java; negated for Sony API) */
    uint8_t  pe;         /* 0=off, 1..13 Picture Effect */
    int8_t   ev;         /* 1/3 EV steps */
    uint8_t  dro;        /* 0=off, 1..5=Lv1..5, 6=Auto */
    char     name[36];
} RecipeEntry;

static const char RL_GROUP_NAMES[RL_NUM_GROUPS][12] = {
    "Sony",
    "Fuji Sim",
    "Fuji Film",
    "Kodak",
    "Cine",
    "Ricoh GR",
    "Leica",
    "Hasselblad",
    "Canon/Nikon",
    "Pana/Oly",
    "Other",
    "Ilford",
};

static const uint8_t RL_GROUP_START[RL_NUM_GROUPS] = {
    0, 8, 24, 29, 43, 47, 55, 59, 60, 65, 69, 72
};

static const RecipeEntry RL_RECIPES[RL_NUM_RECIPES] = {
    {  0u,  1u,  0,  0,  0,  1u,  0u,  0,  0,  0u,  0,  6u, "FACTORY (ST)" },
    {  0u,  4u,  0,  0,  0,  1u,  0u,  0,  0,  0u,  0,  6u, "Sony PT (portrait)" },
    {  0u,  3u,  0,  0,  0,  1u,  0u,  0,  0,  0u,  0,  6u, "Sony NT (neutral)" },
    {  0u,  2u,  0,  0,  0,  1u,  0u,  0,  0,  0u,  0,  6u, "Sony VV (vivid)" },
    {  0u,  2u,  2,  1,  0,  1u,  0u,  0,  0,  0u,  0,  6u, "Sony VV2" },
    {  0u,  3u, -3, -1,  0,  1u,  0u,  1,  0,  0u,  0,  6u, "Sony FL (film-like)" },
    {  0u,  3u, -3, -3,  0,  1u,  0u,  0, -1,  0u,  0,  6u, "Sony IN (instant)" },
    {  0u,  9u, -2, -2,  0,  1u,  0u,  1,  0,  5u,  3,  6u, "Sony SH (soft high-key)" },
    {  1u,  1u,  1,  0,  0,  1u,  0u,  0,  0,  0u,  0,  6u, "Provia" },
    {  1u,  2u,  3,  2,  0,  1u,  0u,  0,  0,  0u,  0,  6u, "Velvia" },
    {  1u,  4u,  0, -1,  0,  1u,  0u,  1,  0,  0u,  1,  6u, "Astia" },
    {  1u,  1u, -1,  2,  0,  1u,  0u,  3,  1,  0u, -1,  6u, "Classic Chrome" },
    {  1u,  1u, -3,  3,  1,  1u,  0u, -1,  1,  0u,  0,  6u, "Classic Negative" },
    {  1u,  1u,  1,  0,  0,  1u,  0u,  3,  0,  0u,  0,  6u, "Nostalgic Neg" },
    {  1u,  1u,  0,  1,  0,  1u,  0u,  0,  0,  0u,  0,  6u, "Reala Ace" },
    {  1u,  4u, -2, -1,  0,  1u,  0u,  0,  0,  0u,  0,  6u, "Pro Neg Std" },
    {  1u,  4u, -2,  1,  0,  1u,  0u,  0,  0,  0u,  0,  6u, "Pro Neg Hi" },
    {  1u,  3u, -3, -2, -1,  1u,  0u,  0,  0,  0u, -1,  3u, "Eterna" },
    {  1u,  3u, -3,  3,  0,  1u,  0u,  0,  0,  0u, -1,  0u, "Eterna Bleach Bypass" },
    {  1u,  6u,  0,  1,  1,  1u,  0u,  0,  0,  0u,  0,  6u, "Acros" },
    {  1u,  6u,  0,  1,  1, 14u, 40u,  0,  0,  0u,  0,  6u, "Acros +Ye (yellow filter)" },
    {  1u,  6u,  0,  0,  0, 14u, 25u,  0,  0,  7u,  0,  6u, "Acros +R (red filter)" },
    {  1u,  6u,  0,  1,  1, 14u, 56u,  0,  4,  0u,  0,  6u, "Acros +G (green filter)" },
    {  1u, 14u,  0,  0,  0,  1u,  0u,  0,  0,  0u,  0,  6u, "Sepia" },
    {  2u,  9u, -2, -2,  0,  1u,  0u, -1,  1,  0u,  2,  6u, "Fuji Pro 400H" },
    {  2u,  2u,  3,  2,  0,  1u,  0u, -1,  0,  0u, -1,  6u, "Fuji Fortia 50" },
    {  2u,  1u,  1,  1,  0,  1u,  0u,  1,  1,  0u,  1,  6u, "Fuji Superia 400" },
    {  2u,  1u,  0,  0,  0,  1u,  0u, -1,  1,  0u,  0,  6u, "Fuji C200" },
    {  2u,  4u, -2, -2,  0,  1u,  0u,  1,  0,  0u,  1,  6u, "Fuji Natura 1600" },
    {  3u,  4u, -3, -2,  0,  1u,  0u,  1, -1,  0u,  2,  6u, "Kodak Portra 160" },
    {  3u,  4u, -1, -1,  0,  1u,  0u,  3,  1,  0u,  2,  6u, "Kodak Portra 400" },
    {  3u,  4u, -2, -2,  0,  1u,  0u,  1,  1,  0u,  1,  6u, "Kodak Portra 800" },
    {  3u,  1u,  2,  1,  0,  1u,  0u,  3,  1,  0u,  1,  6u, "Kodak Gold 200" },
    {  3u,  1u,  0,  0,  0,  1u,  0u,  0,  1,  0u,  1,  6u, "Kodak Ultra Max 400" },
    {  3u,  1u,  1,  1,  0,  1u,  0u,  2,  1,  0u,  1,  6u, "Kodak Color Plus 200" },
    {  3u,  1u,  3,  1,  1,  1u,  0u,  0,  0,  0u, -1,  6u, "Kodak Ektar 100" },
    {  3u,  7u,  3,  1,  0,  1u,  0u, -1,  0,  0u, -1,  6u, "Kodak Ektachrome E100" },
    {  3u,  8u,  3,  2,  1,  1u,  0u, -1,  0,  0u, -1,  6u, "Kodachrome 64" },
    {  3u,  3u, -1,  0,  0, 14u, 32u,  0,  0,  0u,  1,  3u, "Kodak Vision3 500T (daylight)" },
    {  3u,  3u, -2, -3,  0, 14u, 50u,  2,  3,  0u,  1,  3u, "Kodak Vision 200T (Asteroid City)" },
    {  3u,  6u,  0,  2,  2,  1u,  0u,  0,  0,  0u,  1,  6u, "Kodak Tri-X 400" },
    {  3u,  6u,  0,  2,  3,  1u,  0u,  0,  0,  0u,  0,  6u, "Kodak T-Max" },
    {  3u,  6u,  0,  0,  0,  1u,  0u,  0,  0,  7u,  1,  6u, "Kodak Tri-X 1600 (pushed)" },
    {  4u,  1u, -2, -1,  0, 14u, 55u, -1, -1,  0u,  0,  6u, "Cinestill 50D (Blue Velvet)" },
    {  4u,  3u,  0,  0,  0, 14u, 32u,  0, -1,  0u,  1,  6u, "Cinestill 800T" },
    {  4u,  1u,  0, -1,  0, 14u, 60u,  2,  0,  0u,  0,  3u, "Classic Cinema" },
    {  4u,  3u, -2, -2,  0,  1u,  0u,  0,  0,  0u,  0,  5u, "Rec709 Video (flat-ish)" },
    {  5u,  1u,  3,  2,  0,  1u,  0u,  2,  0,  0u, -1,  6u, "GR Positive Film" },
    {  5u,  3u, -2,  1,  0,  1u,  0u, -1,  1,  0u,  1,  6u, "GR Negative Film" },
    {  5u,  3u, -3,  3,  1,  1u,  0u,  0,  0,  0u,  0,  0u, "GR Bleach Bypass" },
    {  5u,  1u, -3, -1,  0,  1u,  0u,  3, -1,  4u,  0,  6u, "GR Retro" },
    {  5u,  2u,  2,  2,  0,  1u,  0u, -2,  4,  0u,  0,  6u, "GR Cross Process" },
    {  5u,  6u,  0,  3,  1,  1u,  0u,  0,  0,  7u,  0,  6u, "GR Hi-Contrast B&W" },
    {  5u,  6u,  0,  2,  2,  1u,  0u,  0,  0,  0u,  0,  6u, "GR Hard Monotone" },
    {  5u,  6u,  0, -2, -1,  1u,  0u,  0,  0,  0u,  0,  6u, "GR Soft Monotone" },
    {  6u,  1u,  1,  1,  0,  1u,  0u,  0,  0,  0u,  0,  6u, "Leica Contemporary" },
    {  6u,  1u, -1,  2,  0,  1u,  0u,  1,  0,  0u,  0,  6u, "Leica Classic" },
    {  6u,  3u, -3, -1,  0,  1u,  0u,  1,  0,  0u,  0,  3u, "Leica Eternal" },
    {  6u,  6u,  0,  2,  1,  1u,  0u,  0,  0,  0u,  0,  6u, "Leica Monochrom" },
    {  7u,  3u, -1, -1,  0,  1u,  0u,  0,  0,  0u,  0,  6u, "Hasselblad HNCS Natural" },
    {  8u,  1u,  1,  1,  0,  1u,  0u,  1, -1,  0u,  0,  6u, "Canon Standard" },
    {  8u,  4u,  0,  0, -1,  1u,  0u,  1, -1,  0u,  0,  6u, "Canon Portrait" },
    {  8u,  3u,  0,  0,  0,  1u,  0u,  0,  0,  0u,  0,  6u, "Canon Faithful" },
    {  8u,  3u, -3, -3, -1,  1u,  0u,  0,  0,  0u,  0,  5u, "Nikon Flat" },
    {  8u,  2u,  1,  1,  1,  1u,  0u,  0,  0,  0u,  0,  6u, "Nikon Vivid" },
    {  9u,  6u,  0,  3,  1,  1u,  0u,  0,  0,  0u,  0,  6u, "Pana L.Monochrome D" },
    {  9u,  3u, -3, -1,  0,  1u,  0u,  2,  0,  0u,  1,  6u, "Pana L.ClassicNeo" },
    {  9u,  2u,  3,  3,  0,  1u,  0u,  0,  0,  0u,  0,  6u, "Olympus Pop Art" },
    {  9u,  9u, -3, -2,  0,  1u,  0u,  0,  0,  0u,  2,  6u, "Olympus Pale & Light" },
    { 10u,  1u,  2,  1,  0,  1u,  0u,  2, -1,  0u,  1,  6u, "Agfa Vista 200" },
    { 10u,  2u,  3,  1,  0,  1u,  0u,  0,  0,  0u,  0,  6u, "Agfa Ultra 100" },
    { 10u,  1u, -3, -2,  0,  1u,  0u,  1, -2,  4u,  1,  6u, "Polaroid / Instax" },
    { 11u,  6u,  0,  1,  0,  1u,  0u,  0,  0,  0u,  1,  6u, "Ilford HP5" },
    { 11u,  6u,  0,  1,  1,  1u,  0u,  0,  0,  0u,  0,  6u, "Ilford FP4" },
    { 11u,  6u,  0,  1,  1,  1u,  0u,  0,  0,  0u,  0,  6u, "Ilford Delta 100" },
    { 11u,  6u,  0,  3, -2,  1u,  0u,  0,  0,  0u,  2,  6u, "Ilford Delta 3200" },
    { 11u,  6u,  0,  2,  2,  1u,  0u,  0,  0,  0u,  0,  6u, "Ilford Pan F 50" },
};

#endif /* RECIPE_LAB_DATA_H */
