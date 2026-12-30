/* The Vulkan GLSL of nv2a_gl -> the GLSL uam takes. The same rewrite as
 * tools/deko3d/k1.py uam_glsl(): keep both equal, or the console's DKSH
 * differ from the built-in ones.
 *   cc -DUAM_GLSL_MAIN uam_glsl.c && ./a.out < in.vert > out.vert */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int word(int c) { return isalnum(c) || c == '_'; }

/* malloc'd; NULL when out of memory. */
char *clx_uam_glsl(const char *src)
{
    size_t cap = strlen(src) * 2 + 1024, n = 0;
    char *out = (char *)malloc(cap), *p;
    int ubo = 0, tex = 0;

    if (!out)
        return NULL;
    while (*src) {
        const char *q, *close, *kind;
        if (strncmp(src, "layout(", 7) || !(close = strchr(src + 7, ')'))) {
            if (n + 2 > cap)
                break;
            out[n++] = *src++;
            continue;
        }
        for (q = close + 1; isspace((unsigned char)*q); q++)
            ;
        if (strncmp(q, "uniform", 7) || !isspace((unsigned char)q[7])) {
            out[n++] = *src++;
            continue;
        }
        for (kind = q + 7; isspace((unsigned char)*kind); kind++)
            ;
        for (q = kind; word((unsigned char)*q); q++)
            ;
        if (q == kind || n + 512 + (size_t)(close - src) > cap) {
            out[n++] = *src++;
            continue;
        }
        {
            char keep[256];
            size_t k = 0;
            int push = 0, is_tex = !strncmp(kind, "sampler", 7);
            const char *a = src + 7;
            while (a <= close) {
                const char *e = a, *t;
                while (e < close && *e != ',')
                    e++;
                t = e;
                while (a < t && isspace((unsigned char)*a))
                    a++;
                while (t > a && isspace((unsigned char)t[-1]))
                    t--;
                if (t - a == 13 && !strncmp(a, "push_constant", 13))
                    push = 1;
                else if (strncmp(a, "set", 3) && strncmp(a, "binding", 7) && k + (size_t)(t - a) + 3 < sizeof keep)
                    k += (size_t)snprintf(keep + k, sizeof keep - k, "%.*s, ", (int)(t - a), a);
                a = e + 1;
            }
            keep[k] = 0;
            if (push)
                n += (size_t)snprintf(out + n, cap - n, "layout(std140, binding = 15) uniform %.*s",
                                      (int)(q - kind), kind);
            else
                n += (size_t)snprintf(out + n, cap - n, "layout(%sbinding = %d) uniform %.*s", keep,
                                      is_tex ? tex++ : ubo++, (int)(q - kind), kind);
        }
        src = q;
    }
    out[n] = 0;
    /* both new names are shorter: in place */
    while ((p = strstr(out, "gl_VertexIndex")))
        memmove(p + 11, p + 14, strlen(p + 14) + 1), memcpy(p, "gl_VertexID", 11);
    while ((p = strstr(out, "gl_InstanceIndex")))
        memmove(p + 13, p + 16, strlen(p + 16) + 1), memcpy(p, "gl_InstanceID", 13);
    return out;
}

#ifdef UAM_GLSL_MAIN
int main(void)
{
    static char in[1 << 20];
    size_t n = fread(in, 1, sizeof in - 1, stdin);
    in[n] = 0;
    fputs(clx_uam_glsl(in), stdout);
    return 0;
}
#endif
