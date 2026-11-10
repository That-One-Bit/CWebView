#define PY_SSIZE_T_CLEAN
#include <Python.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define BLOCK_FRAMES 4096u
#define FMT_SIGNED 1u
#define FMT_FLOAT32 2u

typedef struct { unsigned char *data; size_t size, capacity; } Buffer;
typedef struct { Buffer bytes; unsigned char current; unsigned used; int failed; } BitWriter;

static int reserve(Buffer *b, size_t extra)
{
    size_t need, cap; unsigned char *p;
    if (extra > (size_t)-1 - b->size) return 0;
    need = b->size + extra;
    if (need <= b->capacity) return 1;
    cap = b->capacity ? b->capacity : 256;
    while (cap < need) { if (cap > (size_t)-1 / 2) { cap = need; break; } cap *= 2; }
    p = (unsigned char *)realloc(b->data, cap);
    if (!p) return 0;
    b->data = p; b->capacity = cap; return 1;
}
static int put(Buffer *b, const void *data, size_t n)
{
    if (!reserve(b, n)) return 0;
    if (n) memcpy(b->data + b->size, data, n);
    b->size += n; return 1;
}
static int put_u8(Buffer *b, unsigned v) { unsigned char x=(unsigned char)v; return put(b,&x,1); }
static int put_sample(Buffer *b, int64_t value, unsigned bits)
{
    unsigned char x[4]; unsigned n=bits/8, i;
    uint64_t v=(uint64_t)value;
    for (i=0;i<n;i++) x[i]=(unsigned char)(v>>(8*i));
    return put(b,x,n);
}
static int64_t get_sample(const unsigned char *p, unsigned bits)
{
    uint64_t v=0; unsigned i,n=bits/8;
    for (i=0;i<n;i++) v|=(uint64_t)p[i]<<(8*i);
    if (v & (1ULL<<(bits-1))) return (int64_t)(v - (1ULL << bits));
    return (int64_t)v;
}
static uint64_t zigzag(int64_t v) { return v>=0 ? (uint64_t)v*2u : (uint64_t)(-v)*2u-1u; }
static void bit_write(BitWriter *w, unsigned bit)
{
    if (w->failed) return;
    w->current=(unsigned char)((w->current<<1)|(bit&1u));
    if (++w->used==8) {
        if (!put_u8(&w->bytes,w->current)) w->failed=1;
        w->current=0; w->used=0;
    }
}
static void rice_write(BitWriter *w, uint64_t value, unsigned k)
{
    uint64_t q=value>>k; unsigned i;
    for (i=0;i<(unsigned)q;i++) bit_write(w,0);
    bit_write(w,1);
    for (i=k;i>0;i--) bit_write(w,(unsigned)(value>>(i-1)));
}
static void bit_finish(BitWriter *w)
{
    if (w->used && !put_u8(&w->bytes,(unsigned)w->current<<(8u-w->used))) w->failed=1;
}
static int64_t predictor(const int64_t *v, unsigned index, unsigned order)
{
    if (!order) return 0;
    if (order==1) return v[index-1];
    if (order==2) return 2*v[index-1]-v[index-2];
    if (order==3) return 3*v[index-1]-3*v[index-2]+v[index-3];
    return 4*v[index-1]-6*v[index-2]+4*v[index-3]-v[index-4];
}
static unsigned best_k(const int64_t *residuals, unsigned count)
{
    uint64_t sum=0, best_cost=UINT64_MAX; unsigned i, center, first, last, best=0, k;
    if (!count) return 0;
    for (i=0;i<count;i++) sum+=zigzag(residuals[i]);
    sum/=count;
    center=0; while (sum>1 && center<31) { sum>>=1; center++; }
    first=center ? center-1 : 0; last=center<31 ? center+1 : 31;
    for (k=first;k<=last;k++) {
        uint64_t cost=0;
        for (i=0;i<count;i++) cost+=(zigzag(residuals[i])>>k)+1u+k;
        if (cost<best_cost) { best_cost=cost; best=k; }
    }
    return best;
}
static int encode_channel(Buffer *out, const int64_t *values, unsigned count,
                          unsigned bits)
{
    int64_t *residuals; unsigned order, best_order=0, best_param=0, i, max_order;
    size_t best_size=(size_t)-1; Buffer best_data={0};
    max_order=count>1 ? (count-1<4 ? count-1 : 4) : 0;
    residuals=(int64_t *)malloc((size_t)count*sizeof(int64_t));
    if (!residuals) return 0;
    for (order=0;order<=max_order;order++) {
        BitWriter writer={{0},0,0,0}; unsigned k;
        for (i=order;i<count;i++) residuals[i-order]=values[i]-predictor(values,i,order);
        k=best_k(residuals,count-order);
        for (i=0;i<count-order;i++) rice_write(&writer,zigzag(residuals[i]),k);
        bit_finish(&writer);
        if (writer.failed) { free(writer.bytes.data); free(best_data.data); free(residuals); return 0; }
        if (8u+(size_t)order*(bits/8u)+writer.bytes.size < best_size) {
            free(best_data.data); best_data=writer.bytes; writer.bytes.data=NULL;
            best_size=8u+(size_t)order*(bits/8u)+best_data.size;
            best_order=order; best_param=k;
        }
        free(writer.bytes.data);
    }
    free(residuals);
    if (best_size==(size_t)-1 || best_data.size>0xFFFFFFFFu) { free(best_data.data); return 0; }
    {
        unsigned char header[8]={(unsigned char)best_param,(unsigned char)best_order,0,0,
            (unsigned char)best_data.size,(unsigned char)(best_data.size>>8),
            (unsigned char)(best_data.size>>16),(unsigned char)(best_data.size>>24)};
        if (!put(out,header,8)) { free(best_data.data); return 0; }
    }
    for (i=0;i<best_order;i++) if (!put_sample(out,values[i],bits)) { free(best_data.data); return 0; }
    if (!put(out,best_data.data,best_data.size)) { free(best_data.data); return 0; }
    free(best_data.data);
    return 1;
}

static PyObject *native_encode_samples(PyObject *self, PyObject *args)
{
    Py_buffer input; unsigned long long frames64; unsigned channels,bits,format,width;
    size_t frames, expected, frame=0; Buffer output={0};
    (void)self;
    if (!PyArg_ParseTuple(args,"y*KIII",&input,&frames64,&channels,&bits,&format)) return NULL;
    if (frames64>(unsigned long long)(size_t)-1 || channels<1 || channels>8 ||
        (bits!=8 && bits!=16 && bits!=24 && bits!=32) ||
        (format!=FMT_SIGNED && format!=FMT_FLOAT32) || (format==FMT_FLOAT32 && bits!=32)) {
        PyBuffer_Release(&input); PyErr_SetString(PyExc_ValueError,"unsupported CWA sample layout"); return NULL;
    }
    frames=(size_t)frames64; width=bits/8;
    if (frames>(size_t)-1/channels/width) { PyBuffer_Release(&input); PyErr_SetString(PyExc_OverflowError,"sample buffer too large"); return NULL; }
    expected=frames*channels*width;
    if ((size_t)input.len!=expected) { PyBuffer_Release(&input); PyErr_SetString(PyExc_ValueError,"PCM sample byte count mismatch"); return NULL; }
    while (frame<frames) {
        unsigned count=(unsigned)((frames-frame)>BLOCK_FRAMES?BLOCK_FRAMES:(frames-frame));
        size_t raw_size=(size_t)count*channels*width;
        Buffer compressed={0}; unsigned char block_header[8]; unsigned ch;
        if (format==FMT_FLOAT32) {
            memset(block_header,0,sizeof(block_header));
            block_header[0]=(unsigned char)count; block_header[1]=(unsigned char)(count>>8);
            block_header[2]=(unsigned char)(count>>16); block_header[3]=(unsigned char)(count>>24);
            if (!put(&output,block_header,8) || !put(&output,(const unsigned char *)input.buf+frame*channels*width,raw_size)) goto memory_error;
        } else {
            memset(block_header,0,sizeof(block_header));
            block_header[0]=(unsigned char)count; block_header[1]=(unsigned char)(count>>8);
            block_header[2]=(unsigned char)(count>>16); block_header[3]=(unsigned char)(count>>24);
            block_header[4]=1;
            if (!put(&compressed,block_header,8)) goto memory_error;
            for (ch=0;ch<channels;ch++) {
                int64_t *values=(int64_t *)malloc((size_t)count*sizeof(int64_t)); unsigned i;
                if (!values) { free(compressed.data); goto memory_error; }
                for (i=0;i<count;i++) {
                    size_t index=((frame+i)*channels+ch)*width;
                    values[i]=get_sample((const unsigned char *)input.buf+index,bits);
                }
                if (!encode_channel(&compressed,values,count,bits)) { free(values); free(compressed.data); goto memory_error; }
                free(values);
            }
            if (compressed.size >= 8u+raw_size) {
                block_header[4]=0;
                if (!put(&output,block_header,8) ||
                    !put(&output,(const unsigned char *)input.buf+frame*channels*width,raw_size)) {
                    free(compressed.data); goto memory_error;
                }
            } else if (!put(&output,compressed.data,compressed.size)) {
                free(compressed.data); goto memory_error;
            }
            free(compressed.data);
        }
        frame+=count;
    }
    PyBuffer_Release(&input);
    {
        PyObject *result=PyBytes_FromStringAndSize((const char *)output.data,(Py_ssize_t)output.size);
        free(output.data); return result;
    }
memory_error:
    PyBuffer_Release(&input); free(output.data);
    PyErr_NoMemory(); return NULL;
}

static PyMethodDef methods[]={{"encode_samples",native_encode_samples,METH_VARARGS,"Encode native CWA PCM blocks."},{NULL,NULL,0,NULL}};
static struct PyModuleDef module={PyModuleDef_HEAD_INIT,"cwa_codec_native",NULL,-1,methods};
PyMODINIT_FUNC PyInit_cwa_codec_native(void) { return PyModule_Create(&module); }
