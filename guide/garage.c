/* garage: reads garage-guide.tree with tree.h.
 *   garage check TREE        the checks, one line per fault, exit 1 on any
 *   garage gen TREE OUTDIR   writes OUTDIR/INDEX.md and OUTDIR/pages/NN-NN-slug.md */
#include "tree.h"
#include <ctype.h>
#include <sys/stat.h>

static const char *fields[] = {"cold_pa", "hot_pa", "camber_deg", "caster_deg", "toe_deg", "shock", "shock.bump",
			       "shock.rebound", "bar_front", "bar_rear", "ride_height_m", "fuel_m3", "ballast_kg", NULL};
static int nfault;

/* the word that stands by a number of our own, in the whole tree only (gen.sh sets it): the published one has no such number */
#ifndef OWN_NUMBER
#define OWN_NUMBER "SOURCED"
#endif

static void fault(int line, const char *code, const char *msg)
{
	printf("FAIL %s line %d: %s\n", code, line, msg);
	nfault++;
}
static void report(void *ctx, int line, const char *code, const char *msg)
{
	(void)ctx;
	fault(line, code, msg);
}

static int sources_root(const Tree *t)
{
	for (int i = 0; i < t->nn; i++)
		if (t->n[i].parent < 0 && tree_tag(&t->n[i], "sources"))
			return i;
	return -1;
}
static int in_sub(const Tree *t, int i, int root)
{
	for (; i >= 0; i = t->n[i].parent)
		if (i == root)
			return 1;
	return 0;
}
static int is_source(const Tree *t, int sr, const char *key)
{
	if (sr < 0)
		return 0;
	for (int k = 0; k < t->n[sr].nkid; k++)
		if (!strcmp(t->n[t->n[sr].kid[k]].label, key))
			return 1;
	return 0;
}

static int check(const char *path)
{
	Tree t = {0};
	if (tree_load(&t, path, report, NULL)) {
		fault(0, "LOAD", "cannot read or parse");
		return 1;
	}
	int sr = sources_root(&t), topics = 0, nodes = 0;
	if (sr < 0)
		fault(0, "NOSOURCES", "no top-level node tagged @sources");
	for (int i = 0; i < t.nn; i++) {
		TreeNode *n = &t.n[i];
		char msg[TREE_MAXL + 64];
		if (in_sub(&t, i, sr))
			continue;
		nodes++;
		topics += n->parent < 0;
		if (!n->nkid && !*n->desc) {
			snprintf(msg, sizeof msg, "leaf \"%s\" has no note", n->label);
			fault(n->line, "NONOTE", msg);
		}
		/* each "; " piece of the prose holding a digit carries its label */
		char d[TREE_MAXL];
		snprintf(d, sizeof d, "%s", n->desc);
		int sourced = 0;
		for (char *p = d, *e; p; p = e) {
			e = strstr(p, "; ");
			if (e)
				*e = 0, e += 2;
			sourced |= strstr(p, "SOURCED") != NULL;
			if (strpbrk(p, "0123456789") && !strstr(p, "SOURCED") && !strstr(p, OWN_NUMBER)) {
				snprintf(msg, sizeof msg, "number without SOURCED: \"%s\"", p);
				fault(n->line, "UNLABELED", msg);
			}
		}
		const char *src = tree_tag(n, "src");
		if (sourced && !src)
			fault(n->line, "NOSRC", "SOURCED without an @src tag");
		for (int k = 0; k < n->ntag; k++) {
			int s = !strcmp(n->tag[k].k, "src"), f = !strcmp(n->tag[k].k, "fills");
			if (!s && !f)
				continue;
			char v[TREE_MAXL], *at = v;
			snprintf(v, sizeof v, "%s", n->tag[k].v);
			if (!*v) {
				fault(n->line, s ? "SRCEMPTY" : "FILLSEMPTY", "tag with no value");
				continue;
			}
			for (char *w = tree_tok_(&at); w; w = tree_tok_(&at)) {
				if (s && !is_source(&t, sr, w)) {
					snprintf(msg, sizeof msg, "@src %s is not in Sources", w);
					fault(n->line, "SRCMISSING", msg);
				}
				if (f) {
					int ok = 0;
					for (int j = 0; fields[j]; j++)
						ok |= !strcmp(fields[j], w);
					if (!ok) {
						snprintf(msg, sizeof msg, "@fills %s is not a setup field", w);
						fault(n->line, "FILLSUNKNOWN", msg);
					}
				}
			}
		}
	}
	if (topics < 12)
		fault(0, "FEWTOPICS", "fewer than 12 top-level topics");
	if (nodes < 300)
		fault(0, "FEWNODES", "fewer than 300 nodes");
	printf("%s: %d topics, %d nodes (Sources %d keys apart), %d faults\n", path, topics, nodes,
	       sr >= 0 ? t.n[sr].nkid : 0, nfault);
	tree_free(&t);
	return nfault != 0;
}

static void slug(char *out, size_t cap, const char *s)
{
	size_t o = 0;
	int dash = 0;
	for (; *s && o + 2 < cap; s++) {
		if (isalnum((unsigned char)*s)) {
			if (dash && o)
				out[o++] = '-';
			out[o++] = (char)tolower((unsigned char)*s);
			dash = 0;
		} else
			dash = 1;
	}
	out[o] = 0;
}

/* tags as plain words after a node's note */
static void tagline(FILE *f, const TreeNode *n)
{
	const char *v;
	if ((v = tree_tag(n, "fills")))
		fprintf(f, " *(fills: %s)*", v);
	if (tree_tag(n, "safety"))
		fprintf(f, " **SAFETY**");
	if (tree_tag(n, "offroad"))
		fprintf(f, " *(off-road use only)*");
	if ((v = tree_tag(n, "src")))
		fprintf(f, " [%s]", v);
}

static void addkeys(const TreeNode *n, char keys[][128], int *nk)
{
	const char *v = tree_tag(n, "src");
	if (!v)
		return;
	char b[TREE_MAXL], *at = b;
	snprintf(b, sizeof b, "%s", v);
	for (char *w = tree_tok_(&at); w; w = tree_tok_(&at)) {
		int seen = 0;
		for (int i = 0; i < *nk; i++)
			seen |= !strcmp(keys[i], w);
		if (!seen && *nk < 256 && strlen(w) < 128)
			memcpy(keys[(*nk)++], w, strlen(w) + 1);
	}
}

static void walk(FILE *f, const Tree *t, int i, int lvl, char keys[][128], int *nk)
{
	const TreeNode *n = &t->n[i];
	fprintf(f, "%*s- %s**%s**", 2 * lvl, "", n->prefix == '~' ? "see " : "", n->label);
	if (*n->desc)
		fprintf(f, ": %s", n->desc);
	tagline(f, n);
	fputc('\n', f);
	addkeys(n, keys, nk);
	for (int k = 0; k < n->nkid; k++)
		walk(f, t, n->kid[k], lvl + 1, keys, nk);
}

static const char *source_note(const Tree *t, int sr, const char *key)
{
	for (int k = 0; sr >= 0 && k < t->n[sr].nkid; k++)
		if (!strcmp(t->n[t->n[sr].kid[k]].label, key))
			return t->n[t->n[sr].kid[k]].note;
	return "MISSING";
}

static int gen(const char *path, const char *dir)
{
	Tree t = {0};
	char p[4096];
	if (tree_load(&t, path, NULL, NULL))
		return fprintf(stderr, "garage: cannot read %s\n", path), 1;
	int sr = sources_root(&t);
	snprintf(p, sizeof p, "%s/pages", dir);
	mkdir(dir, 0755), mkdir(p, 0755);
	snprintf(p, sizeof p, "%s/INDEX.md", dir);
	FILE *ix = fopen(p, "w");
	if (!ix)
		return perror(p), 1;
	fprintf(ix, "# Garage guide: index\n\nGenerated by gen.sh from garage-guide.tree. Edit the tree, not this file.\n"
		    "A draft, not finished: notes are phrases, and every number says SOURCED, with its source, or %s.\n",
		    strcmp(OWN_NUMBER, "SOURCED") ? OWN_NUMBER : "is left out. The car maker's service manual and the event's rule book come first");
	int ti = 0;
	for (int r = 0; r < t.nn; r++) {
		const TreeNode *top = &t.n[r];
		if (top->parent >= 0 || r == sr)
			continue;
		ti++;
		fprintf(ix, "\n## %d. %s\n\n%s\n\n", ti, top->label, top->desc);
		for (int s = 0; s < top->nkid; s++) {
			const TreeNode *sub = &t.n[top->kid[s]];
			char sl[256], name[300];
			slug(sl, sizeof sl, sub->label);
			snprintf(name, sizeof name, "%02d-%02d-%s.md", ti, s + 1, sl);
			fprintf(ix, "- [%s](pages/%s): %s\n", sub->label, name, sub->desc);
			snprintf(p, sizeof p, "%s/pages/%s", dir, name);
			FILE *f = fopen(p, "w");
			if (!f)
				return perror(p), 1;
			static char keys[256][128];
			int nk = 0;
			addkeys(top, keys, &nk);
			fprintf(f, "# %s\n\nPart of: %s. Generated from garage-guide.tree, edit the tree.\n\n", sub->label,
				top->label);
			if (*sub->desc)
				fprintf(f, "%s", sub->desc);
			tagline(f, sub);
			fprintf(f, "\n\n");
			addkeys(sub, keys, &nk);
			for (int k = 0; k < sub->nkid; k++) {
				const TreeNode *h = &t.n[sub->kid[k]];
				fprintf(f, "## %s%s\n\n", h->prefix == '~' ? "See: " : "", h->label);
				if (*h->desc || h->ntag) {
					fprintf(f, "%s", h->desc);
					tagline(f, h);
					fprintf(f, "\n\n");
				}
				addkeys(h, keys, &nk);
				for (int g = 0; g < h->nkid; g++)
					walk(f, &t, h->kid[g], 0, keys, &nk);
				if (h->nkid)
					fputc('\n', f);
			}
			fprintf(f, "## Sources\n\n");
			if (!nk)
				fprintf(f, "- none cited on this page yet\n");
			for (int k = 0; k < nk; k++)
				fprintf(f, "- %s: %s\n", keys[k], source_note(&t, sr, keys[k]));
			if (fclose(f))
				return perror(p), 1;
		}
	}
	fprintf(ix, "\n## Sources\n\n");
	for (int k = 0; sr >= 0 && k < t.n[sr].nkid; k++)
		fprintf(ix, "- %s: %s\n", t.n[t.n[sr].kid[k]].label, t.n[t.n[sr].kid[k]].note);
	if (fclose(ix))
		return perror("INDEX.md"), 1;
	tree_free(&t);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc == 3 && !strcmp(argv[1], "check"))
		return check(argv[2]);
	if (argc == 4 && !strcmp(argv[1], "gen"))
		return gen(argv[2], argv[3]);
	fprintf(stderr, "usage: garage check TREE | garage gen TREE OUTDIR\n");
	return 2;
}
