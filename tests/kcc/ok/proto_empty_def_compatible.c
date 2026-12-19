int f(void);
int f() { return 0; }
int g() { return f(); }
int g(void);
int h(void) { return g(); }
