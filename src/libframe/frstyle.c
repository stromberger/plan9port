#include <u.h>
#include <libc.h>
#include <draw.h>
#include <mouse.h>
#include <frame.h>

/* redraw p0..p1 as it is, selection included */
static void
drawrange(Frame *f, ulong p0, ulong p1)
{
	ulong a, b;

	/* before, inside and after the selection */
	a = p0;
	b = p1 < f->p0 ? p1 : f->p0;
	if(a < b)
		frdrawsel0(f, frptofchar(f, a), a, b, f->cols[BACK], f->cols[TEXT]);
	a = p0 > f->p0 ? p0 : f->p0;
	b = p1 < f->p1 ? p1 : f->p1;
	if(a < b)
		frdrawsel0(f, frptofchar(f, a), a, b, f->cols[HIGH], f->cols[HTEXT]);
	a = p0 > f->p1 ? p0 : f->p1;
	b = p1;
	if(a < b)
		frdrawsel0(f, frptofchar(f, a), a, b, f->cols[BACK], f->cols[TEXT]);
}

/*
 * Some style changed a box's width: lay the whole frame out again.
 * The frame may end up holding fewer characters; the caller refills it.
 */
static void
relayout(Frame *f)
{
	Rune *r;
	uchar *st, *s;
	ulong n, p0, p1, i;
	int nb, k, w;
	Frbox *b;

	n = f->nchars;
	r = malloc((n+1)*sizeof r[0]);
	st = malloc(n+1);
	if(r==nil || st==nil)
		drawerror(f->display, "frrestyle: out of memory");
	i = 0;
	for(nb=0; nb<f->nbox; nb++){
		b = &f->box[nb];
		if(b->nrune < 0){
			r[i] = b->bc;
			st[i++] = b->style;
			continue;
		}
		s = b->ptr;
		for(k=0; k<b->nrune; k++){
			w = chartorune(&r[i], (char*)s);
			s += w;
			st[i++] = b->style;
		}
	}
	p0 = f->p0;
	p1 = f->p1;
	if(f->p0==f->p1 && f->ticked)
		frtick(f, frptofchar(f, f->p0), 0);
	if(f->nbox)
		_frdelbox(f, 0, f->nbox-1);
	f->nchars = 0;
	f->nlines = 0;
	f->p0 = f->p1 = 0;
	f->lastlinefull = 0;
	draw(f->b, f->r, f->cols[BACK], nil, ZP);
	_frinsertstyled(f, r, r+i, st, 0);
	/* frinsert moved the empty selection to the end; put it back */
	if(f->p0==f->p1 && f->ticked)
		frtick(f, frptofchar(f, f->p0), 0);
	f->p0 = p0 < f->nchars ? p0 : f->nchars;
	f->p1 = p1 < f->nchars ? p1 : f->nchars;
	if(f->p0 == f->p1)
		frtick(f, frptofchar(f, f->p0), 1);
	else
		frdrawsel0(f, frptofchar(f, f->p0), f->p0, f->p1, f->cols[HIGH], f->cols[HTEXT]);
	free(r);
	free(st);
}

/*
 * frrestyle gives the characters p0..p1 the styles st[0..p1-p0],
 * redrawing only what changed.  Boxes are split only where styles
 * change.  Returns 0 if nothing changed, 1 if it redrew in place,
 * 2 if a width changed and the frame was laid out again (it may then
 * hold fewer characters and need refilling).
 */
int
frrestyle(Frame *f, ulong p0, ulong p1, uchar *st)
{
	Frbox *b;
	ulong p, c0, c1;
	int nb, nr, m, k, w, changed, wider, ticked;

	if(f->b==nil || p0>=f->nchars || p0>=p1)
		return 0;
	if(p1 > f->nchars)
		p1 = f->nchars;
	changed = wider = 0;
	c0 = p1;
	c1 = p0;
	p = 0;
	for(nb=0; nb<f->nbox && p<p1; nb++){
		b = &f->box[nb];
		nr = NRUNE(b);
		if(p+nr <= p0){
			p += nr;
			continue;
		}
		if(p < p0){
			/* box starts before the range: split only if its part in the range changes */
			for(k=p0-p; k<nr && p+k<p1; k++)
				if(st[p+k-p0] != b->style)
					break;
			if(k==nr || p+k>=p1){
				p += nr;
				continue;
			}
			k = p0-p;
			_frsplitbox(f, nb, k);
			p += k;
			continue;	/* the next box starts at p0 */
		}
		/* m: length of the run of equal styles starting at p, within this box */
		for(m=1; m<nr && p+m<p1 && st[p+m-p0]==st[p-p0]; m++)
			;
		if(st[p-p0] == b->style){
			if(m==nr || p+m>=p1){
				p += nr;
				continue;
			}
			_frsplitbox(f, nb, m);
			p += m;
			continue;
		}
		if(m < nr){
			_frsplitbox(f, nb, m);
			b = &f->box[nb];
		}
		b->style = st[p-p0];
		if(b->nrune < 0){	/* tab or newline: nothing to redraw */
			p++;
			continue;
		}
		w = stringwidth(_frfont(f, b), (char*)b->ptr);
		if(w != b->wid){
			wider = 1;
			b->wid = w;
		}
		changed = 1;
		if(p < c0)
			c0 = p;
		p += NRUNE(b);
		if(p > c1)
			c1 = p;
	}
	if(!changed)
		return 0;
	if(wider){
		relayout(f);
		return 2;
	}
	ticked = f->p0==f->p1 && f->ticked;
	if(ticked)
		frtick(f, frptofchar(f, f->p0), 0);
	drawrange(f, c0, c1);
	if(ticked)
		frtick(f, frptofchar(f, f->p0), 1);
	return 1;
}
