/** Parse-checks every app source with Babel (JSX-aware) — a poor man's
 *  compile check that runs anywhere node does: `npm run check`. */
const { parse } = require('@babel/parser');
const fs = require('fs');
const path = require('path');

const roots = [path.join(__dirname, '..', 'App.js'), path.join(__dirname, '..', 'src')];
const files = [];
function walk(p) {
    const st = fs.statSync(p);
    if (st.isDirectory()) fs.readdirSync(p).forEach((f) => walk(path.join(p, f)));
    else if (p.endsWith('.js')) files.push(p);
}
roots.forEach(walk);

let fail = 0;
for (const f of files) {
    try {
        parse(fs.readFileSync(f, 'utf8'), {
            sourceType: 'module',
            plugins: ['jsx'],
        });
        console.log('OK   ', path.relative(process.cwd(), f));
    } catch (e) {
        fail++;
        console.log('FAIL ', path.relative(process.cwd(), f), '—', e.message);
    }
}
console.log(fail ? `\n${fail} file(s) failed` : `\nAll ${files.length} files parse cleanly`);
process.exit(fail ? 1 : 0);
