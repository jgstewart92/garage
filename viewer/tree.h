/* tree.h: the .tree parser, for the viewer and the guide. libc only.
 * The syntax: '#' lines and blank lines are skipped; depth is the tab count, else leading spaces / 2; a node's parent is
 * the nearest shallower line; '|' splits segments; any whitespace token "@x" is a tag, wherever it sits, and its value is
 * the words after it in its own segment, up to the next tag; the name is segment one without its tags, right-stripped of
 * " ,-" and the middle dot; a leading '~' marks a borrowed node (defined in full elsewhere), '+' a group. note is the later
 * segments with their tags, " | " between; desc is their prose without tags or tag values, "; " between.
 * Use: Tree t = {0}; if (tree_load(&t, path, NULL, NULL)) fail; ... t.n[i] ...; tree_free(&t);
 * A report function, if given, hears each odd indentation (code "P0") and why a parse stopped. */
#ifndef TREE_H
#define TREE_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { TREE_MAXT = 32, TREE_MAXL = 4096, TREE_MAXDEPTH = 511 };

typedef struct { char *k, *v; } TreeTag;
typedef struct {
	int line, depth, tdepth, parent, nkid, *kid; /* depth as written; tdepth: the depth in the tree; parent -1 at a root */
	char prefix;                                  /* '~' borrowed, '+' group, else 0 */
	char *label, *note, *desc;
	TreeTag tag[TREE_MAXT];
	int ntag;
} TreeNode;
typedef struct { TreeNode *n; int nn, cap; } Tree;
typedef void (*tree_report_fn)(void *ctx, int line, const char *code, const char *msg);

static inline char *tree_dup_(const char *s)
{
	size_t n = strlen(s) + 1;
	char *d = malloc(n);
	return d ? memcpy(d, s, n) : NULL;
}

/* the next token of *at, split on space, tab, CR, FF, VT; NULL at the end */
static inline char *tree_tok_(char **at)
{
	char *s = *at;
	while (*s && strchr(" \t\r\f\v", *s))
		s++;
	if (!*s)
		return *at = s, NULL;
	char *e = s;
	while (*e && !strchr(" \t\r\f\v", *e))
		e++;
	if (*e)
		*e++ = 0;
	*at = e;
	return s;
}

static inline char *tree_trim_(char *s)
{
	char *e;
	while (*s == ' ' || *s == '\t')
		s++;
	e = s + strlen(s);
	while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\n' || e[-1] == '\r'))
		*--e = 0;
	return s;
}

static inline void tree_rstrip_name_(char *s)
{
	size_t n = strlen(s);
	for (;;) {
		if (n && (s[n - 1] == ' ' || s[n - 1] == ',' || s[n - 1] == '-'))
			n--;
		else if (n >= 2 && (unsigned char)s[n - 2] == 0xC2 && (unsigned char)s[n - 1] == 0xB7)
			n -= 2;
		else
			break;
		s[n] = 0;
	}
}

static inline const char *tree_tag(const TreeNode *n, const char *k)
{
	for (int t = 0; t < n->ntag; t++)
		if (!strcmp(n->tag[t].k, k))
			return n->tag[t].v;
	return NULL;
}

static inline void tree_free(Tree *t)
{
	for (int i = 0; i < t->nn; i++) {
		TreeNode *n = &t->n[i];
		for (int j = 0; j < n->ntag; j++)
			free(n->tag[j].k), free(n->tag[j].v);
		free(n->kid), free(n->label), free(n->note), free(n->desc);
	}
	free(t->n);
	t->n = NULL, t->nn = t->cap = 0;
}

/* 0 when read; -1 when it stops (too deep, out of memory); the nodes read so far stay */
static inline int tree_parse(Tree *t, FILE *f, tree_report_fn report, void *ctx)
{
	char buf[TREE_MAXL], msg[160];
	int stack[TREE_MAXDEPTH + 1], sd = 0, ln = 0;
	while (fgets(buf, sizeof buf, f)) {
		ln++;
		char *s = buf;
		int sp = 0, tabs = 0;
		while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\f' || *s == '\v') {
			tabs += *s == '\t';
			sp += *s == ' ';
			s++;
		}
		s = tree_trim_(s);
		if (!*s || *s == '#')
			continue;
		if (sd >= TREE_MAXDEPTH) {
			if (report)
				report(ctx, ln, "TOO_DEEP", "tree too large");
			return -1;
		}
		if (t->nn == t->cap) {
			int cap = t->cap ? 2 * t->cap : 256;
			TreeNode *g = realloc(t->n, sizeof *g * (size_t)cap);
			if (!g) {
				if (report)
					report(ctx, ln, "MEMORY", "out of memory");
				return -1;
			}
			t->n = g, t->cap = cap;
		}
		TreeNode *n = &t->n[t->nn];
		memset(n, 0, sizeof *n);
		int d = tabs ? tabs : sp / 2;
		n->line = ln;
		n->depth = d;
		if (!tabs && sp % 2 && report) {
			snprintf(msg, sizeof msg, "line %d: indent of %d spaces is not a multiple of 2", ln, sp);
			report(ctx, ln, "P0", msg);
		}
		while (sd && t->n[stack[sd - 1]].depth >= d)
			sd--;
		if (sd && d > t->n[stack[sd - 1]].depth + 1 && report) {
			snprintf(msg, sizeof msg, "line %d: indent jumps more than one level", ln);
			report(ctx, ln, "P0", msg);
		}
		n->parent = sd ? stack[sd - 1] : -1;
		n->tdepth = sd;

		char name[TREE_MAXL] = "", note[TREE_MAXL] = "", desc[TREE_MAXL] = "";
		int seg = 0;
		for (char *part = s, *bar; part; part = bar, seg++) {
			bar = strchr(part, '|');
			if (bar)
				*bar++ = 0;
			char keep[TREE_MAXL] = "", prose[TREE_MAXL] = "", *at = part;
			int open = -1;
			for (char *tok = tree_tok_(&at); tok; tok = tree_tok_(&at)) {
				if (tok[0] == '@' && tok[1]) {
					if (n->ntag < TREE_MAXT) {
						open = n->ntag++;
						n->tag[open].k = tree_dup_(tok + 1);
						n->tag[open].v = tree_dup_("");
					}
					continue;
				}
				if (open >= 0) {
					char *v = n->tag[open].v;
					size_t lv = strlen(v);
					v = realloc(v, lv + strlen(tok) + 2);
					sprintf(v + lv, "%s%s", lv ? " " : "", tok);
					n->tag[open].v = v;
				}
				if (strlen(keep) + strlen(tok) + 2 < sizeof keep)
					sprintf(keep + strlen(keep), "%s%s", *keep ? " " : "", tok);
				if (open < 0 && strlen(prose) + strlen(tok) + 2 < sizeof prose)
					sprintf(prose + strlen(prose), "%s%s", *prose ? " " : "", tok);
			}
			if (seg == 0)
				snprintf(name, sizeof name, "%s", keep);
			else if (*keep && strlen(note) + strlen(keep) + 4 < sizeof note)
				sprintf(note + strlen(note), "%s%s", *note ? " | " : "", keep);
			if (seg > 0 && *prose && strlen(desc) + strlen(prose) + 4 < sizeof desc)
				sprintf(desc + strlen(desc), "%s%s", *desc ? "; " : "", prose);
		}
		char *nm = name;
		if (*nm == '+' || *nm == '~') {
			n->prefix = *nm++;
			nm = tree_trim_(nm);
		}
		tree_rstrip_name_(nm);
		n->label = tree_dup_(nm);
		n->note = tree_dup_(note);
		n->desc = tree_dup_(desc);
		if (n->parent >= 0) {
			TreeNode *p = &t->n[n->parent];
			int *k = realloc(p->kid, sizeof(int) * (size_t)(p->nkid + 1));
			if (!k)
				return -1;
			p->kid = k;
			p->kid[p->nkid++] = t->nn;
		}
		stack[sd++] = t->nn++;
	}
	return 0;
}

static inline int tree_load(Tree *t, const char *path, tree_report_fn report, void *ctx)
{
	FILE *f = fopen(path, "r");
	if (!f)
		return -1;
	int r = tree_parse(t, f, report, ctx);
	fclose(f);
	return r;
}
#endif
