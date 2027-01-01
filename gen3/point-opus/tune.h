#pragma once
// "target:own:slack:fill:span:tight:sweeps", trailing parts optional. For benches only.
inline rows::Tuning parse(const char* s) {
    rows::Tuning t; sscanf(s, "%d:%d:%d:%d:%d:%d:%d", &t.target, &t.own, &t.slack, &t.fill, &t.span, &t.tight, &t.sweeps); return t;
}
