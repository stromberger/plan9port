/*
 * Syntax highlighting: text styles (fonts and colors) for body
 * windows.  tsglue.c works out each character's style with
 * tree-sitter; textrestyle hands the styles of the visible text to
 * libframe, which keeps a style per character and redraws only
 * what changed.  Files tree-sitter does not know stay plain.
 */
#include <u.h>
#include <libc.h>
#include <draw.h>
#include <thread.h>
#include <cursor.h>
#include <mouse.h>
#include <keyboard.h>
#include <frame.h>
#include <fcall.h>
#include <plumb.h>
#include <libsec.h>
#include "dat.h"
#include "fns.h"

/*
 * Styles.  Each body frame gets a style table (fonts and colors);
 * libframe keeps a style per character and draws it, so selection,
 * typing and scrolling all draw styled text by themselves.
 * textrestyle computes the styles of the visible text and hands
 * them to frrestyle, which redraws only what changed.
 */
typedef struct Stylecache Stylecache;
struct Stylecache
{
	Font	*base;
	Frstyle	st[NSTYLE];
};
static Stylecache stylecache[8];

/* the bold or italic version of base (fontsrv names), or nil */
static Font*
variant(Font *base, char *face)
{
	char *spec, *name, *p, *q;
	Font *f;

	/*
	 * Use the name the font was opened with: on a hidpi display
	 * base->name is already the doubled size (13a -> 26a), and
	 * openfont would double it again.
	 */
	spec = base->namespec ? base->namespec : base->name;
	if(spec == nil)
		return nil;
	spec = estrdup(spec);
	if((p = strchr(spec, ',')) != nil)	/* lodpi,hidpi: use lodpi */
		*p = 0;
	p = strstr(spec, "-Regular/");
	if(p == nil){
		free(spec);
		return nil;
	}
	name = emalloc(strlen(spec)+strlen(face)+1);
	memmove(name, spec, p-spec);
	q = name+(p-spec);
	sprint(q, "-%s%s", face, p+strlen("-Regular"));
	f = openfont(display, name);
	free(name);
	free(spec);
	if(f!=nil && (f->height!=base->height || f->ascent!=base->ascent)){
		freefont(f);
		f = nil;
	}
	return f;
}

static Image*
color(ulong rgba)
{
	return allocimage(display, Rect(0, 0, 1, 1), screen->chan, 1, rgba);
}

Frstyle*
textstyles(Font *base)
{
	static Image *cols[NSTYLE], *keywordcol;
	Stylecache *c;
	Font *bold, *italic;
	int i;

	for(i=0; i<nelem(stylecache); i++)
		if(stylecache[i].base == base)
			return stylecache[i].st;
	if(cols[Skeyword] == nil){
		cols[Scomment] = color(0x6E6E5CFF);	/* grey */
		cols[Sstring] = color(0x2D6B2DFF);	/* green */
		cols[Snumber] = color(0x8A2A7AFF);	/* plum */
		cols[Sconstant] = color(0x8A2A7AFF);
		cols[Stype] = color(0x1F5C8AFF);	/* blue */
		cols[Sfunction] = color(0x3B3B8CFF);	/* indigo */
		cols[Spreproc] = color(0x8A5A00FF);	/* brown */
		cols[Skeyword] = display->black;
		keywordcol = color(0x1A1A6EFF);	/* dark blue */
	}
	for(i=0; i<nelem(stylecache); i++)
		if(stylecache[i].base == nil)
			break;
	if(i == nelem(stylecache))
		i = 0;	/* forget one; fonts are few */
	c = &stylecache[i];
	c->base = base;
	bold = variant(base, "Bold");
	italic = variant(base, "Italic");
	memset(c->st, 0, sizeof c->st);
	c->st[Skeyword].font = bold;
	c->st[Spreproc].font = bold;
	c->st[Scomment].font = italic;
	for(i=1; i<NSTYLE; i++)
		c->st[i].col = cols[i];
	if(bold == nil)	/* black would look plain: color keywords instead */
		c->st[Skeyword].col = keywordcol;
	return c->st;
}

void
textrestyle(Text *t)
{
	Frame *f;
	uchar *st;
	int n, k, tries;

	f = &t->fr;
	if(frselecting || t->what!=Body || t->w==nil || f->noredraw || f->styles==nil)
		return;
	for(tries=0; tries<2 && f->nchars>0; tries++){
		n = f->nchars;
		st = emalloc(n);	/* zeroed: plain */
		k = 0;
		if(syntaxflag && !t->w->isdir)
			k = tsstyles(t, st, n);
		if(k < 0){	/* not now */
			free(st);
			return;
		}
		n = frrestyle(f, 0, n, st);
		free(st);
		if(n != 2)
			break;
		/* a font of another width relaid the frame out: refill and go again */
		textfill(t);
	}
}
