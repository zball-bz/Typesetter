// Canvas measurement backend (OffscreenCanvas; v2 §6 backend 1).
export class CanvasMeasurer {
  constructor() {
    this.ctx = new OffscreenCanvas(8, 8).getContext('2d');
    if ('textRendering' in this.ctx) this.ctx.textRendering = 'geometricPrecision';
    this.fontKey = '';
    this.lang = '';
    this.dppx = 1;
  }
  setStyle({ family, sizePx, weight, italic, lang = '', dppx = 1 }) {
    const fam = (family && String(family).trim()) || 'serif';
    const font = `${italic ? 'italic ' : ''}${weight} ${sizePx}px ${fam}`;
    if (font !== this.fontKey) {
      this.ctx.font = font;
      this.fontKey = font;
    }
    if (lang !== this.lang) {
      this.lang = lang;
      if ('lang' in this.ctx) {
        try { this.ctx.lang = lang || 'und'; } catch { /* ignore invalid tag on canvas */ }
      }
    }
    this.dppx = dppx || 1;
  }
  width(s) {
    return this.ctx.measureText(s).width;
  }
  vmet() {
    const m = this.ctx.measureText('Mg');
    return {
      ascent: m.fontBoundingBoxAscent ?? this.ctx.measureText('M').actualBoundingBoxAscent * 1.2,
      descent: m.fontBoundingBoxDescent ?? this.ctx.measureText('g').actualBoundingBoxDescent * 1.2,
    };
  }
  ink() {
    return {
      ascent: this.ctx.measureText('H').actualBoundingBoxAscent,
      descent: this.ctx.measureText('p').actualBoundingBoxDescent,
    };
  }
}
