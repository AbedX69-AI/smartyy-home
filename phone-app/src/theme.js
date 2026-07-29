/** Shared look & feel — mirrors the website's palette. */
export const C = {
    bg: '#070a12',
    surface: '#121a2e',
    surface2: '#19233d',
    line: 'rgba(255,255,255,0.09)',
    line2: 'rgba(255,255,255,0.16)',
    txt: '#eaf0ff',
    dim: '#9fb0d0',
    mute: '#67769a',
    blue: '#5b8bff',
    teal: '#19e3c4',
    purple: '#b06bff',
    pink: '#ff6b9d',
    gold: '#ffd166',
};

export const card = {
    backgroundColor: C.surface,
    borderColor: C.line,
    borderWidth: 1,
    borderRadius: 16,
    padding: 16,
};

export const btn = {
    borderWidth: 1,
    borderColor: C.line2,
    backgroundColor: 'rgba(255,255,255,0.05)',
    borderRadius: 10,
    paddingVertical: 10,
    paddingHorizontal: 16,
    alignItems: 'center',
};

export const btnPrimary = {
    ...btn,
    backgroundColor: C.blue,
    borderColor: 'transparent',
};

export const btnText = { color: C.txt, fontWeight: '700', fontSize: 14 };

export const input = {
    color: C.txt,
    backgroundColor: 'rgba(255,255,255,0.05)',
    borderColor: C.line2,
    borderWidth: 1,
    borderRadius: 10,
    paddingVertical: 10,
    paddingHorizontal: 13,
    fontSize: 15,
};
