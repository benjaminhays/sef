/* See LICENSE file for copyright and license details. */

/* what to look up: { Hebrew (-h), English (-e) }
 * "language", "language|version title" or an abbreviation from below */
static const char *versions[] = { "hebrew", "jps1985" };

/* abbreviations, for -t and versions[] */
static const struct { const char *name, *version; } abbrevs[] = {
	{ "jps1917", "english|The Holy Scriptures: A New Translation (JPS 1917)" },
	{ "jps1985", "english|Tanakh: The Holy Scriptures, published by JPS" },
	{ "jps2023", "english|THE JPS TANAKH: Gender-Sensitive Edition" },
	{ "koren",   "english|The Koren Jerusalem Bible" },
	/* Torah only */
	{ "fox",     "english|The Five Books of Moses, by Everett Fox. New York, Schocken Books, 1995" },
	{ "mam",     "hebrew|Miqra according to the Masorah" },
	{ "taamei",  "hebrew|Tanach with Ta'amei Hamikra" },
	{ "nikkud",  "hebrew|Tanach with Nikkud" },
	{ "plain",   "hebrew|Tanach with Text Only" },
};

static const char *pager  = "less -FR"; /* if $PAGER is unset */
static const char *prompt = "sef> ";
static const long timeout = 20;         /* seconds */
static const char *apiurl = "https://www.sefaria.org/api/v3/texts/";
