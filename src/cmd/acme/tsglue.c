/*
 * Syntax highlighting with tree-sitter.  The runtime is vendored in
 * ts/; grammars are loaded at run time (see loadlang).
 *
 * Each File whose name has a known suffix keeps a syntax tree.
 * Edits to the file are reported with tsinsert and tsdelete, which
 * edit the tree; the next tsstyles reparses incrementally and runs
 * the language's highlights query over the visible text, turning
 * capture names into acme text styles.
 *
 * Text is handed to tree-sitter as 32-bit Runes straight from the
 * Buffer (TSInputEncodingCustom), so rune position q is byte 4*q.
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
#include <regexp.h>
#include "dat.h"
#include "fns.h"
#include "ts/lib/include/tree_sitter/api.h"
#include <dlfcn.h>

/*
 * Grammars are loaded at run time from the directory $acmegrammars
 * (set by the nix package), which holds one directory per language,
 * as nixpkgs builds them:
 *	$acmegrammars/rust/parser			shared library, exports tree_sitter_rust
 *	$acmegrammars/rust/queries/highlights.scm
 * Languages whose grammar is not there are not highlighted.
 */
typedef struct Tslang Tslang;
struct Tslang
{
	char	*name;	/* directory and tree_sitter_<name> */
	char	*suffixes;	/* space separated; "/Makefile" matches a whole name */
	char	*inherits;	/* also use this language's highlights, after our own */
	int	tried;
	const TSLanguage	*lang;
	char	*src;	/* highlights query */
	TSQuery	*query;
	int	broken;	/* query did not compile */
	signed char	*capstyle;	/* style for each capture id, -1 to ignore */
	Reprog	**re;	/* compiled #match? regexps by string id */
};

static Tslang langs[] = {
	{ "c", ".c .h" },
	{ "cpp", ".cc .cpp .cxx .hh .hpp .hxx", "c" },
	{ "rust", ".rs" },
	{ "go", ".go" },
	{ "python", ".py" },
	{ "bash", ".sh .bash" },
	{ "rocq", ".v" },
	{ "lean", ".lean" },
	{ "agda", ".agda" },
	{ "haskell", ".hs" },
	{ "ocaml", ".ml" },
	{ "javascript", ".js .mjs .cjs .jsx" },
	{ "typescript", ".ts .mts .cts", "javascript" },
	{ "tsx", ".tsx", "javascript" },
	{ "nix", ".nix" },
	{ "json", ".json" },
	{ "toml", ".toml" },
	{ "yaml", ".yaml .yml" },
	{ "lua", ".lua" },
	{ "java", ".java" },
	{ "zig", ".zig" },
	{ "swift", ".swift" },
	{ "julia", ".jl" },
	{ "make", ".mk /Makefile /makefile /GNUmakefile" },
};

static Tslang* findlang(char*);

static char*
readall(char *file)
{
	int fd;
	Dir *d;
	char *s;
	long n;

	fd = open(file, OREAD);
	if(fd < 0)
		return nil;
	d = dirfstat(fd);
	if(d == nil){
		close(fd);
		return nil;
	}
	s = emalloc(d->length+1);
	n = readn(fd, s, d->length);
	free(d);
	close(fd);
	if(n < 0){
		free(s);
		return nil;
	}
	s[n] = 0;
	return s;
}

static char*
highlights(char *dir, char *name)
{
	char *file, *s;

	file = smprint("%s/%s/queries/highlights.scm", dir, name);
	s = readall(file);
	free(file);
	if(s == nil){	/* some grammars nest queries by language */
		file = smprint("%s/%s/queries/%s/highlights.scm", dir, name, name);
		s = readall(file);
		free(file);
	}
	return s;
}

/* load l's grammar and highlights query; 0 if unavailable */
static int
loadlang(Tslang *l)
{
	char *dir, *file, *sym, *s, *t;
	void *h;
	const TSLanguage *(*fn)(void);
	Tslang *p;
	uint v;

	if(l->tried)
		return l->lang != nil;
	l->tried = TRUE;
	dir = getenv("acmegrammars");
	if(dir==nil || dir[0]==0)
		return 0;
	file = smprint("%s/%s/parser", dir, l->name);
	h = dlopen(file, RTLD_NOW|RTLD_LOCAL);
	free(file);
	if(h == nil)
		return 0;	/* not installed: quietly plain */
	sym = smprint("tree_sitter_%s", l->name);
	fn = (const TSLanguage*(*)(void))dlsym(h, sym);
	free(sym);
	if(fn == nil){
		warning(nil, "acme: grammar %s: no tree_sitter_%s\n", l->name, l->name);
		return 0;
	}
	v = ts_language_abi_version(fn());
	if(v<TREE_SITTER_MIN_COMPATIBLE_LANGUAGE_VERSION || v>TREE_SITTER_LANGUAGE_VERSION){
		warning(nil, "acme: grammar %s has ABI %ud; this acme supports %d to %d\n",
			l->name, v, TREE_SITTER_MIN_COMPATIBLE_LANGUAGE_VERSION, TREE_SITTER_LANGUAGE_VERSION);
		return 0;
	}
	s = highlights(dir, l->name);
	t = nil;
	if(l->inherits!=nil && (p=findlang(l->inherits))!=nil)
		t = highlights(dir, p->name);
	if(s==nil && t==nil){
		warning(nil, "acme: grammar %s has no queries/highlights.scm\n", l->name);
		return 0;
	}
	/* our patterns first: earlier patterns win */
	if(s!=nil && t!=nil){
		l->src = smprint("%s\n%s", s, t);
		free(s);
		free(t);
	}else
		l->src = s!=nil ? s : t;	/* typescript: nixpkgs ships no queries; javascript's fit */
	l->lang = fn();
	return 1;
}

static Tslang*
findlang(char *name)
{
	int i;

	for(i=0; i<nelem(langs); i++)
		if(strcmp(langs[i].name, name) == 0)
			return &langs[i];
	return nil;
}

typedef struct Tsfile Tsfile;
struct Tsfile
{
	Tslang	*l;
	TSTree	*tree;
	int	dirty;	/* edited since parsed */
	uint	pq;	/* point cache: there are prow newlines before pq */
	uint	prow;
};

static TSParser *parser;
static TSQueryCursor *cursor;

/* plan9port's regerror exits; a bad pattern should only fail its predicate */
void
regerror9(char *s)
{
	USED(s);
}

/* does the file name end in suffix s (k bytes)? */
static int
endsin(File *f, char *s, int k)
{
	int i, n;

	n = f->nname;
	if(k > n || (k == n && s[0] != '/'))
		return 0;
	for(i=0; i<k; i++)
		if(f->name[n-k+i] != s[i])
			return 0;
	return 1;
}

static Tslang*
langfor(File *f)
{
	int i, k;
	char *s;

	for(i=0; i<nelem(langs); i++)
		for(s=langs[i].suffixes; *s; s+=k){
			while(*s == ' ')
				s++;
			for(k=0; s[k] && s[k]!=' '; k++)
				;
			if(k>0 && endsin(f, s, k))
				return loadlang(&langs[i]) ? &langs[i] : nil;
		}
	return nil;
}

static Tsfile*
tsfile(File *f)
{
	Tsfile *ts;

	ts = f->ts;
	if(ts == nil){
		ts = emalloc(sizeof *ts);
		f->ts = ts;
	}
	return ts;
}

void
tsreset(File *f)
{
	Tsfile *ts;

	ts = f->ts;
	if(ts == nil)
		return;
	if(ts->tree)
		ts_tree_delete(ts->tree);
	ts->tree = nil;
	ts->pq = ts->prow = 0;
}

void
tsclose(File *f)
{
	tsreset(f);
	free(f->ts);
	f->ts = nil;
}

int
tsactive(File *f)
{
	return syntaxflag && langfor(f)!=nil;
}

/*
 * Points.  Tree edits need row/column positions as well as byte
 * offsets; columns are in bytes, so 4 per rune.
 */
static uint
countnl(File *f, uint q0, uint q1)
{
	Rune *r;
	uint n, i, nl;

	nl = 0;
	r = fbufalloc();
	while(q0 < q1){
		n = q1-q0;
		if(n > RBUFSIZE)
			n = RBUFSIZE;
		bufread(&f->b, q0, r, n);
		for(i=0; i<n; i++)
			if(r[i] == '\n')
				nl++;
		q0 += n;
	}
	fbuffree(r);
	return nl;
}

static TSPoint
point(File *f, Tsfile *ts, uint q)
{
	TSPoint p;
	Rune r[64];
	uint bol, n, i;

	if(ts->pq > f->b.nc)
		ts->pq = ts->prow = 0;
	if(q >= ts->pq)
		ts->prow += countnl(f, ts->pq, q);
	else
		ts->prow -= countnl(f, q, ts->pq);
	ts->pq = q;
	/* beginning of line */
	bol = q;
	while(bol > 0){
		n = bol < nelem(r) ? bol : nelem(r);
		bufread(&f->b, bol-n, r, n);
		for(i=n; i>0 && r[i-1]!='\n'; i--)
			;
		bol -= n-i;
		if(i > 0)
			break;
	}
	p.row = ts->prow;
	p.column = 4*(q-bol);
	return p;
}

/* where text r[0..n) inserted at point p ends */
static TSPoint
advance(TSPoint p, Rune *r, uint n)
{
	uint i;

	for(i=0; i<n; i++)
		if(r[i] == '\n'){
			p.row++;
			p.column = 0;
		}else
			p.column += 4;
	return p;
}

/* r[0..n) is about to be inserted at q0 (the text before q0 is unchanged) */
void
tsinsert(File *f, uint q0, Rune *r, uint n)
{
	Tsfile *ts;
	TSInputEdit e;

	ts = f->ts;
	if(ts==nil || ts->tree==nil || n==0)
		return;
	e.start_byte = 4*q0;
	e.old_end_byte = 4*q0;
	e.new_end_byte = 4*(q0+n);
	e.start_point = point(f, ts, q0);
	e.old_end_point = e.start_point;
	e.new_end_point = advance(e.start_point, r, n);
	ts_tree_edit(ts->tree, &e);
	ts->dirty = TRUE;
}

/* q0..q1 is about to be deleted */
void
tsdelete(File *f, uint q0, uint q1)
{
	Tsfile *ts;
	TSInputEdit e;
	TSPoint p0;
	uint row0;

	ts = f->ts;
	if(ts==nil || ts->tree==nil || q0>=q1)
		return;
	p0 = point(f, ts, q0);
	row0 = ts->prow;
	e.start_byte = 4*q0;
	e.old_end_byte = 4*q1;
	e.new_end_byte = 4*q0;
	e.start_point = p0;
	e.old_end_point = point(f, ts, q1);
	e.new_end_point = p0;
	ts_tree_edit(ts->tree, &e);
	/* q0 stays valid after the deletion */
	ts->pq = q0;
	ts->prow = row0;
	ts->dirty = TRUE;
}

/*
 * Parsing input: the Buffer, a chunk at a time.
 */
static Rune readbuf[2048];

static const char*
tsread(void *v, uint32_t byte, TSPoint p, uint32_t *nread)
{
	File *f;
	uint q, n;

	USED(p);
	f = v;
	q = byte/4;
	if(q >= f->b.nc){
		*nread = 0;
		return "";
	}
	n = f->b.nc-q;
	if(n > nelem(readbuf))
		n = nelem(readbuf);
	bufread(&f->b, q, readbuf, n);
	*nread = 4*n;
	return (char*)readbuf;
}

static uint32_t
tsdecode(const uint8_t *s, uint32_t len, int32_t *cp)
{
	Rune r;

	if(len < 4){
		*cp = -1;
		return len;
	}
	memmove(&r, s, 4);
	*cp = r;
	return 4;
}

static int
parse(File *f, Tsfile *ts)
{
	TSInput in;
	TSTree *t;

	if(ts->tree!=nil && !ts->dirty)
		return 0;
	if(parser == nil)
		parser = ts_parser_new();
	if(!ts_parser_set_language(parser, ts->l->lang))
		return -1;
	in.payload = f;
	in.read = tsread;
	in.encoding = TSInputEncodingCustom;
	in.decode = tsdecode;
	t = ts_parser_parse(parser, ts->tree, in);
	if(t == nil)
		return -1;
	if(ts->tree)
		ts_tree_delete(ts->tree);
	ts->tree = t;
	ts->dirty = FALSE;
	return 0;
}

/*
 * Capture names to styles, after the names in tree-sitter's
 * highlight queries.  Names not listed (variable, property,
 * operator, punctuation, ...) are plain and take no part.
 */
static struct {
	char	*prefix;
	int	style;
} capnames[] = {
	"keyword", Skeyword,
	"conditional", Skeyword,
	"repeat", Skeyword,
	"include", Skeyword,
	"exception", Skeyword,
	"storageclass", Skeyword,
	"comment", Scomment,
	"string", Sstring,
	"character", Sstring,
	"escape", Sstring,
	"number", Snumber,
	"float", Snumber,
	"boolean", Sconstant,
	"constant", Sconstant,
	"type", Stype,
	"constructor", Stype,
	"function.macro", Spreproc,
	"function", Sfunction,
	"method", Sfunction,
	"attribute", Spreproc,
	"label", Spreproc,
	"preproc", Spreproc,
	"define", Spreproc,
};

static int
capstyle(char *name, uint len)
{
	int i, k;

	for(i=0; i<nelem(capnames); i++){
		k = strlen(capnames[i].prefix);
		if(len>=k && memcmp(name, capnames[i].prefix, k)==0 && (len==k || name[k]=='.'))
			return capnames[i].style;
	}
	return -1;
}

static TSQuery*
query(Tslang *l)
{
	uint32_t off, i, n, len;
	TSQueryError err;
	const char *name;

	if(l->query!=nil || l->broken)
		return l->query;
	l->query = ts_query_new(l->lang, l->src, strlen(l->src), &off, &err);
	if(l->query == nil){
		warning(nil, "acme: tree-sitter %s highlights query error %d at %ud\n", l->name, err, off);
		l->broken = TRUE;
		return nil;
	}
	n = ts_query_capture_count(l->query);
	l->capstyle = emalloc(n+1);
	for(i=0; i<n; i++){
		name = ts_query_capture_name_for_id(l->query, i, &len);
		l->capstyle[i] = capstyle((char*)name, len);
	}
	l->re = emalloc((ts_query_string_count(l->query)+1)*sizeof l->re[0]);
	return l->query;
}

/*
 * Predicates.  The C library leaves text predicates to the caller;
 * #eq?, #match?, #any-of? and their negations are done here,
 * anything else is taken to hold.
 */

/* text of a node, as UTF-8 in buf; nil if it is too long */
static char*
nodetext(File *f, TSNode n, char *buf, int nbuf)
{
	uint q0, q1, m;
	Rune r[128];

	q0 = ts_node_start_byte(n)/4;
	q1 = ts_node_end_byte(n)/4;
	if(q1-q0 >= nelem(r) || q1 > f->b.nc)
		return nil;
	m = q1-q0;
	bufread(&f->b, q0, r, m);
	snprint(buf, nbuf, "%.*S", m, r);
	return buf;
}

/* plan 9 regexps have no \d \w \s */
static Reprog*
compile(char *s)
{
	char *t, *p, *te;
	int incls, n;
	Reprog *re;

	n = 16*strlen(s)+16;	/* each \\d grows to at most 12 */
	t = emalloc(n);
	te = t+n;
	p = t;
	incls = 0;
	for(; *s; s++){
		if(*s == '[' && !incls)
			incls = 1;
		else if(*s == ']' && incls)
			incls = 0;
		if(*s=='\\' && s[1]!=0 && strchr("dws", s[1])){
			s++;
			switch(*s){
			case 'd':
				p = seprint(p, te, "%s", incls ? "0-9" : "[0-9]");
				break;
			case 'w':
				p = seprint(p, te, "%s", incls ? "A-Za-z0-9_" : "[A-Za-z0-9_]");
				break;
			case 's':
				p = seprint(p, te, "%s", incls ? " \t\n" : "[ \t\n]");
				break;
			}
			continue;
		}
		*p++ = *s;
	}
	*p = 0;
	re = regcomp(t);
	free(t);
	return re;
}

static char*
capturetext(File *f, TSQueryMatch *m, uint32_t id, char *buf, int nbuf)
{
	int i;

	for(i=0; i<m->capture_count; i++)
		if(m->captures[i].index == id)
			return nodetext(f, m->captures[i].node, buf, nbuf);
	return nil;
}

static int
predicatesok(File *f, Tslang *l, TSQueryMatch *m)
{
	const TSQueryPredicateStep *s, *e;
	uint32_t n, len;
	const char *op, *str;
	char a[512], b[512], *ta, *tb;
	int neg, ok, k;
	Reprog *re;

	s = ts_query_predicates_for_pattern(l->query, m->pattern_index, &n);
	for(e=s+n; s<e; ){
		if(s->type != TSQueryPredicateStepTypeString){
			while(s<e && s->type!=TSQueryPredicateStepTypeDone)
				s++;
			s++;
			continue;
		}
		op = ts_query_string_value_for_id(l->query, s->value_id, &len);
		s++;
		neg = strncmp(op, "not-", 4)==0;
		if(neg)
			op += 4;
		ok = 1;
		if(strcmp(op, "eq?")==0 && s+1<e && s->type==TSQueryPredicateStepTypeCapture){
			ta = capturetext(f, m, s->value_id, a, sizeof a);
			if(s[1].type == TSQueryPredicateStepTypeCapture)
				tb = capturetext(f, m, s[1].value_id, b, sizeof b);
			else
				tb = (char*)ts_query_string_value_for_id(l->query, s[1].value_id, &len);
			ok = ta!=nil && tb!=nil && strcmp(ta, tb)==0;
		}else if((strcmp(op, "match?")==0 || strcmp(op, "lua-match?")==0)
		&& s+1<e && s->type==TSQueryPredicateStepTypeCapture && s[1].type==TSQueryPredicateStepTypeString){
			re = l->re[s[1].value_id];
			if(re == nil){
				str = ts_query_string_value_for_id(l->query, s[1].value_id, &len);
				re = compile((char*)str);
				l->re[s[1].value_id] = re;
			}
			ta = capturetext(f, m, s->value_id, a, sizeof a);
			ok = re!=nil && ta!=nil && regexec(re, ta, nil, 0)>0;
		}else if(strcmp(op, "any-of?")==0 && s<e && s->type==TSQueryPredicateStepTypeCapture){
			ta = capturetext(f, m, s->value_id, a, sizeof a);
			ok = 0;
			for(k=1; s+k<e && s[k].type==TSQueryPredicateStepTypeString; k++){
				str = ts_query_string_value_for_id(l->query, s[k].value_id, &len);
				if(ta!=nil && strcmp(ta, str)==0)
					ok = 1;
			}
		}else
			neg = 0;	/* unknown: holds */
		if(ok == neg)
			return 0;
		while(s<e && s->type!=TSQueryPredicateStepTypeDone)
			s++;
		s++;
	}
	return 1;
}

/*
 * tsstyles fills st[0..n) with the styles of the n runes from t->org.
 * Returns 0 if tree-sitter does not handle this file (use the
 * keyword scanner), 1 if st is filled, -1 if styles should be left
 * alone for now.
 */
int
tsstyles(Text *t, uchar *st, int n)
{
	File *f;
	Tsfile *ts;
	Tslang *l;
	TSQuery *q;
	TSQueryMatch m;
	TSNode node;
	uint *ownlen, len, s, e, k;
	ushort *ownpat;
	int i, sty;

	f = t->file;
	l = langfor(f);
	if(l == nil){
		if(f->ts)
			tsclose(f);
		return 0;
	}
	if(t->ncache > 0)	/* typing not in the file yet */
		return -1;
	q = query(l);
	if(q == nil)
		return 0;
	ts = tsfile(f);
	if(ts->l != l){
		tsreset(f);
		ts->l = l;
	}
	if(parse(f, ts) < 0)
		return 0;
	if(cursor == nil)
		cursor = ts_query_cursor_new();

	ownlen = emalloc(n*sizeof ownlen[0]);
	ownpat = emalloc(n*sizeof ownpat[0]);
	ts_query_cursor_set_byte_range(cursor, 4*t->org, 4*(t->org+n));
	ts_query_cursor_exec(cursor, q, ts_tree_root_node(ts->tree));
	while(ts_query_cursor_next_match(cursor, &m)){
		if(!predicatesok(f, l, &m))
			continue;
		for(i=0; i<m.capture_count; i++){
			sty = l->capstyle[m.captures[i].index];
			if(sty < 0)
				continue;
			node = m.captures[i].node;
			s = ts_node_start_byte(node)/4;
			e = ts_node_end_byte(node)/4;
			len = e-s;
			if(s < t->org)
				s = t->org;
			if(e > t->org+n)
				e = t->org+n;
			/* inner nodes beat outer ones; earlier patterns beat later ones */
			for(k=s; k<e; k++){
				if(ownlen[k-t->org]==0 || len<ownlen[k-t->org]
				|| (len==ownlen[k-t->org] && m.pattern_index<ownpat[k-t->org])){
					st[k-t->org] = sty;
					ownlen[k-t->org] = len;
					ownpat[k-t->org] = m.pattern_index;
				}
			}
		}
	}
	free(ownlen);
	free(ownpat);
	return 1;
}
