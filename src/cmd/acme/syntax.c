/*
 * Keyword highlighting: keywords of the window's language, chosen by
 * file name suffix, are drawn in bold.  libframe draws in one font,
 * so after the frame is drawn the keywords are drawn again on top,
 * each glyph twice, the second copy one device pixel to the right.
 * That keeps every character's width, so layout is unchanged.
 *
 * A simple scanner skips strings and comments, so keywords inside
 * them stay plain.  Strings end at the end of the line; block
 * comments may start above the window (up to Lookback runes up).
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

static char *ckw[] = {
	"auto", "break", "case", "char", "const", "continue", "default", "do",
	"double", "else", "enum", "extern", "float", "for", "goto", "if",
	"inline", "int", "long", "register", "restrict", "return", "short",
	"signed", "sizeof", "static", "struct", "switch", "typedef", "union",
	"unsigned", "void", "volatile", "while", "bool", "true", "false",
	"NULL", "nil",
	/* C++ */
	"class", "namespace", "template", "typename", "public", "private",
	"protected", "virtual", "new", "delete", "this", "using", "nullptr",
	"constexpr", "override", "operator", "try", "catch", "throw", "auto",
	nil
};

static char *gokw[] = {
	"break", "case", "chan", "const", "continue", "default", "defer",
	"else", "fallthrough", "for", "func", "go", "goto", "if", "import",
	"interface", "map", "package", "range", "return", "select", "struct",
	"switch", "type", "var", "nil", "true", "false",
	nil
};

static char *rustkw[] = {
	"as", "async", "await", "break", "const", "continue", "crate", "dyn",
	"else", "enum", "extern", "false", "fn", "for", "if", "impl", "in",
	"let", "loop", "match", "mod", "move", "mut", "pub", "ref", "return",
	"self", "Self", "static", "struct", "super", "trait", "true", "type",
	"unsafe", "use", "where", "while",
	nil
};

static char *pykw[] = {
	"and", "as", "assert", "async", "await", "break", "class", "continue",
	"def", "del", "elif", "else", "except", "finally", "for", "from",
	"global", "if", "import", "in", "is", "lambda", "nonlocal", "not",
	"or", "pass", "raise", "return", "try", "while", "with", "yield",
	"None", "True", "False",
	nil
};

static char *jskw[] = {
	"async", "await", "break", "case", "catch", "class", "const",
	"continue", "default", "delete", "do", "else", "export", "extends",
	"finally", "for", "from", "function", "if", "import", "in",
	"instanceof", "interface", "let", "new", "of", "return", "switch",
	"this", "throw", "try", "type", "typeof", "var", "void", "while",
	"yield", "null", "undefined", "true", "false",
	nil
};

static char *shkw[] = {
	"if", "then", "else", "elif", "fi", "for", "while", "until", "do",
	"done", "case", "esac", "in", "function", "return", "local",
	"export", "break", "continue",
	/* rc */
	"fn", "switch", "not",
	nil
};

static char *leankw[] = {
	"def", "theorem", "lemma", "example", "structure", "inductive",
	"class", "instance", "where", "match", "with", "fun", "let", "have",
	"show", "from", "by", "import", "open", "namespace", "section", "end",
	"variable", "if", "then", "else", "do", "return", "for", "in",
	"abbrev", "axiom", "deriving", "private", "protected", "noncomputable",
	"partial", "mutual", "calc", "universe",
	nil
};

static char *coqkw[] = {
	"Definition", "Theorem", "Lemma", "Example", "Corollary", "Proof",
	"Qed", "Defined", "Admitted", "Fixpoint", "Inductive", "Record",
	"Structure", "Class", "Instance", "Module", "End", "Section",
	"Variable", "Variables", "Hypothesis", "Require", "Import", "Export",
	"Notation", "Ltac", "match", "with", "end", "fun", "let", "in",
	"forall", "exists", "if", "then", "else", "return",
	nil
};

static char *hskw[] = {
	"module", "import", "where", "data", "type", "newtype", "class",
	"instance", "interface", "implementation", "record", "let", "in",
	"case", "of", "if", "then", "else", "do", "deriving", "namespace",
	"mutual", "total", "partial", "public", "export", "private",
	nil
};

static char *swiftkw[] = {
	"func", "var", "let", "if", "else", "guard", "for", "in", "while",
	"repeat", "return", "switch", "case", "default", "break", "continue",
	"struct", "class", "enum", "protocol", "extension", "import", "self",
	"Self", "init", "deinit", "throws", "throw", "try", "catch", "do",
	"async", "await", "private", "public", "internal", "fileprivate",
	"static", "where", "nil", "true", "false", "some", "any",
	nil
};

typedef struct Lang Lang;
struct Lang
{
	char	**kw;
	char	*line;	/* line comment */
	char	*bopen;	/* block comment */
	char	*bclose;
	char	*quotes;	/* string delimiters */
	int	hashword;	/* line comment only after blank or at line start (sh) */
};

static Lang Lc = { ckw, "//", "/*", "*/", "\"'" };
static Lang Lgo = { gokw, "//", "/*", "*/", "\"'`" };
static Lang Lrust = { rustkw, "//", "/*", "*/", "\"" };
static Lang Lpy = { pykw, "#", nil, nil, "\"'" };
static Lang Ljs = { jskw, "//", "/*", "*/", "\"'`" };
static Lang Lsh = { shkw, "#", nil, nil, "\"'", 1 };
static Lang Llean = { leankw, "--", "/-", "-/", "\"" };
static Lang Lcoq = { coqkw, nil, "(*", "*)", "\"" };
static Lang Lhs = { hskw, "--", "{-", "-}", "\"" };
static Lang Lswift = { swiftkw, "//", "/*", "*/", "\"" };

static struct {
	char	*suffix;
	Lang	*lang;
} langs[] = {
	".c", &Lc, ".h", &Lc, ".cc", &Lc, ".cpp", &Lc, ".hpp", &Lc, ".m", &Lc,
	".y", &Lc, ".go", &Lgo, ".rs", &Lrust, ".py", &Lpy,
	".js", &Ljs, ".ts", &Ljs, ".jsx", &Ljs, ".tsx", &Ljs, ".mjs", &Ljs,
	".sh", &Lsh, ".bash", &Lsh, ".zsh", &Lsh, ".rc", &Lsh,
	".lean", &Llean, ".v", &Lcoq, ".hs", &Lhs, ".idr", &Lhs,
	".swift", &Lswift,
	nil, nil
};

static Lang*
language(Text *t)
{
	int i, j, k, n;
	Rune *name;

	name = t->file->name;
	n = t->file->nname;
	for(i=0; langs[i].suffix; i++){
		k = strlen(langs[i].suffix);
		if(k >= n)
			continue;
		for(j=0; j<k; j++)
			if(name[n-k+j] != langs[i].suffix[j])
				break;
		if(j == k)
			return langs[i].lang;
	}
	return nil;
}

enum {
	Code,
	Linecomment,
	Blockcomment,
	String,

	Lookback = 64*1024	/* runes scanned above the window for block comments */
};

typedef struct Scan Scan;
struct Scan
{
	Lang	*l;
	int	state;
	Rune	quote;	/* that opened the String */
};

static int
hasprefix(Rune *r, int n, char *s)
{
	int i;

	if(s == nil)
		return 0;
	for(i=0; s[i]; i++)
		if(i>=n || r[i]!=s[i])
			return 0;
	return i;
}

/*
 * scan advances over r[i], or a whole comment delimiter starting there,
 * and returns the index after it.  *code says whether r[i] is code.
 */
static int
scan(Scan *s, Rune *r, int i, int n, int *code)
{
	int k;
	Lang *l;

	l = s->l;
	*code = 0;
	if(r[i] == '\n'){
		if(s->state != Blockcomment)
			s->state = Code;
		return i+1;
	}
	switch(s->state){
	case Linecomment:
		return i+1;
	case Blockcomment:
		if((k = hasprefix(r+i, n-i, l->bclose)) > 0){
			s->state = Code;
			return i+k;
		}
		return i+1;
	case String:
		if(r[i]=='\\' && i+1<n && r[i+1]!='\n')
			return i+2;
		if(r[i] == s->quote)
			s->state = Code;
		return i+1;
	}
	if((k = hasprefix(r+i, n-i, l->bopen)) > 0){
		s->state = Blockcomment;
		return i+k;
	}
	if((k = hasprefix(r+i, n-i, l->line)) > 0)
	if(!l->hashword || i==0 || r[i-1]==' ' || r[i-1]=='\t' || r[i-1]=='\n'){
		s->state = Linecomment;
		return i+k;
	}
	if(l->quotes && r[i]<0x80 && strchr(l->quotes, r[i])){
		s->state = String;
		s->quote = r[i];
		return i+1;
	}
	*code = 1;
	return i+1;
}

/* the scanner's state at the window origin */
static int
startstate(Text *t, Lang *l)
{
	Scan s;
	Rune *r;
	uint q0;
	int i, n, code;

	if(l->bopen==nil || t->org==0)
		return Code;
	if(t->ncache>0 && t->cq0<t->org)	/* typed text not in the file yet */
		return Code;
	q0 = 0;
	if(t->org > Lookback)
		q0 = t->org-Lookback;
	n = t->org-q0;
	r = runemalloc(n);
	bufread(&t->file->b, q0, r, n);
	i = 0;
	if(q0 > 0)	/* start at a line boundary */
		while(i<n && r[i++]!='\n')
			;
	s.l = l;
	s.state = Code;
	while(i < n)
		i = scan(&s, r, i, n, &code);
	free(r);
	return s.state==Blockcomment ? Blockcomment : Code;
}

static int
iskeyword(char **kw, Rune *r, int n)
{
	int i;
	char *s;

	for(; *kw; kw++){
		s = *kw;
		for(i=0; i<n && s[i]!=0 && s[i]==r[i]; i++)
			;
		if(i==n && s[i]==0)
			return TRUE;
	}
	return FALSE;
}

/* draw r[i:j], frame positions i..j, in bold */
static void
drawbold(Text *t, Rune *r, int i, int j)
{
	Frame *f;
	Point p0, p1, p;
	Rectangle c, oclip;
	int k, sel, d, orepl;
	Image *b;

	f = &t->fr;
	b = f->b;
	p0 = frptofchar(f, i);
	p1 = frptofchar(f, j);
	if(p0.y != p1.y)	/* wraps; leave it plain */
		return;
	c = Rect(p0.x, p0.y, p1.x, p0.y+f->font->height);
	oclip = b->clipr;
	orepl = b->repl;
	replclipr(b, 0, c);
	d = scalesize(display, 1);
	p = p0;
	for(k=i; k<j; k++){
		sel = f->p0<=k && k<f->p1;
		c.min.x = p.x;
		c.max.x = p.x + runestringnwidth(f->font, r+k, 1);
		draw(b, c, f->cols[sel ? HIGH : BACK], nil, ZP);
		runestringn(b, p, f->cols[sel ? HTEXT : TEXT], ZP, f->font, r+k, 1);
		runestringn(b, Pt(p.x+d, p.y), f->cols[sel ? HTEXT : TEXT], ZP, f->font, r+k, 1);
		p.x = c.max.x;
	}
	replclipr(b, orepl, oclip);
}

/*
 * When text is inserted or deleted, libframe slides the pixels
 * already on screen instead of redrawing them, so a word that was
 * bold stays bold even if it is no longer a keyword (break -> breeak).
 * textsyntaxedit records the range that changed; textdrawkeywords
 * redraws the words there plain before bolding keywords again.
 */
void
textsyntaxedit(Text *t, uint q0, uint q1, int insert)
{
	uint n;

	n = q1-q0;
	if(!t->syndirty){
		t->syndirty = TRUE;
		t->syn0 = q0;
		t->syn1 = insert ? q1 : q0;
		return;
	}
	if(insert){
		if(t->syn1 >= q0)
			t->syn1 += n;
		if(t->syn0 > q0)
			t->syn0 += n;
		if(q0 < t->syn0)
			t->syn0 = q0;
		if(q1 > t->syn1)
			t->syn1 = q1;
	}else{
		if(t->syn1 > q0)
			t->syn1 = t->syn1 > q1 ? t->syn1-n : q0;
		if(t->syn0 > q0)
			t->syn0 = t->syn0 > q1 ? t->syn0-n : q0;
		if(q0 < t->syn0)
			t->syn0 = q0;
		if(q0 > t->syn1)
			t->syn1 = q0;
	}
}

/* draw the character at frame position k plain */
static void
drawplain(Text *t, Rune *r, int k)
{
	Frame *f;
	Point p;
	Rectangle c, oclip;
	int sel, orepl;
	Image *b;

	f = &t->fr;
	b = f->b;
	p = frptofchar(f, k);
	c = Rect(p.x, p.y, p.x+runestringnwidth(f->font, r+k, 1), p.y+f->font->height);
	if(c.max.x > f->r.max.x || c.max.y > f->r.max.y)
		return;
	sel = f->p0<=k && k<f->p1;
	oclip = b->clipr;
	orepl = b->repl;
	replclipr(b, 0, c);
	draw(b, c, f->cols[sel ? HIGH : BACK], nil, ZP);
	runestringn(b, p, f->cols[sel ? HTEXT : TEXT], ZP, f->font, r+k, 1);
	replclipr(b, orepl, oclip);
}

void
textdrawkeywords(Text *t)
{
	Frame *f;
	Frbox *b;
	Rune *r;
	uchar *s;
	Lang *l;
	Scan sc;
	int i, j, k, n, retick, code;

	f = &t->fr;
	if(frselecting || !syntaxflag || t->what!=Body || t->w==nil || t->w->isdir || f->noredraw || f->nchars==0)
		return;
	l = language(t);
	if(l == nil)
		return;

	/* the frame's text is exactly what is on screen, typing included */
	r = runemalloc(f->nchars);
	n = 0;
	for(i=0; i<f->nbox && n<f->nchars; i++){
		b = &f->box[i];
		if(b->nrune < 0){
			r[n++] = b->bc;
			continue;
		}
		s = b->ptr;
		for(k=0; k<b->nrune && n<f->nchars; k++)
			s += chartorune(&r[n++], (char*)s);
	}

	retick = f->p0==f->p1 && f->ticked;
	if(retick)
		frtick(f, frptofchar(f, f->p0), 0);

	/*
	 * Unbold the words on the edited lines: an edit can change
	 * the words themselves, or start or end a string or comment
	 * later on the line.
	 */
	if(t->syndirty){
		t->syndirty = FALSE;
		if(t->syn1 >= t->org && t->syn0 <= t->org+n){
			i = t->syn0 > t->org ? t->syn0-t->org : 0;
			j = t->syn1-t->org < n ? t->syn1-t->org : n;
			while(i>0 && r[i-1]!='\n')
				i--;
			while(j<n && r[j]!='\n')
				j++;
			for(k=i; k<j; k++)
				if(isalnum(r[k]))
					drawplain(t, r, k);
		}
	}
	sc.l = l;
	sc.state = startstate(t, l);
	for(i=0; i<n; i=j){
		j = scan(&sc, r, i, n, &code);
		if(!code || !isalnum(r[i]))
			continue;
		for(j=i; j<n && isalnum(r[j]); j++)
			;
		if(iskeyword(l->kw, r+i, j-i))
			drawbold(t, r, i, j);
	}
	if(retick)
		frtick(f, frptofchar(f, f->p0), 1);
	free(r);
}
