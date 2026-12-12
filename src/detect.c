/* What's in front and what's behind in each wallpaper: its subject, cut out
   by BiRefNet lite, and how near each part of it is, from Depth Anything V2
   small. Both run on the processor through ONNX Runtime, which is opened when
   it's there rather than linked: none of it comes with callia-picker. Settings'
   Download button (callia-picker detect install) fetches the three files into
   ~/.local/share/callia-picker/detect, checked against the hashes below.

   The work is a process of its own, callia-picker detect, started by whatever
   finds a wallpaper without its maps and ending when none is left. One runs at
   a time (the lock), niced, and the first to go if memory runs out: the
   subject's model needs over 4 GB while it looks at a picture, so it waits
   until that much is free. The results are small JPEGs beside the thumbnails
   (gallery.c), and how far it is is in the status file, for settings. */
#define _GNU_SOURCE
#include "callia.h"
#include "desk.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <lauxlib.h>
#include <limits.h>
#include <lua.h>
#include <malloc.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <onnxruntime_c_api.h>

#define API_VERSION 16 /* The vendored header's; any later runtime has it too. */
#define SUBJECT_SIDE 1024
#define DEPTH_SIDE 518
#define PATCH 14             /* Depth's sides are multiples of it. */
#define SUBJECT_MB 5200      /* Free memory before the subject's model runs: its 4.4 GB and some left over. */
#define SUBJECT_TOTAL_MB 7000 /* With less in all, that never comes. */

static const struct part {
    const char *name, *url, *sha256;
    long long size; /* Of the download. */
    const char *member; /* In a .tgz: the one file of it that's kept. */
} parts[] = {
    {"libonnxruntime.so",
     "https://github.com/microsoft/onnxruntime/releases/download/v1.32.0/onnxruntime-linux-x64-1.32.0.tgz",
     "bb169b7e374731730d2ae406fb39de7be4b315f413a9132efe896261c31bb503", 13425244,
     "onnxruntime-linux-x64-1.32.0/lib/libonnxruntime.so.1.32.0"},
    {"depth.onnx",
     "https://huggingface.co/onnx-community/depth-anything-v2-small/resolve/"
     "4472b7362082ad9968fee890ca0f1e5aca36b93d/onnx/model_quantized.onnx",
     "fcf51f1b230362b28690bb9d1809bf0431f29cad20534e3f589bd7285547f20d", 27258801, NULL},
    {"subject.onnx",
     "https://huggingface.co/onnx-community/BiRefNet_lite-ONNX/resolve/"
     "de15b22ba131738a16dff04aab8bdf8dc32e3ac1/onnx/model_fp16.onnx",
     "d39b897ceb16ae654c1731f3dba0cf9b368d9cae74b5a57459b455cc8bfec402", 114538221, NULL},
};
enum { PARTS = sizeof parts / sizeof *parts };

/* Files */

static bool part_path(char *out, size_t size, const char *name)
{
    const char *base = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
    int n;
    if (base && base[0] == '/')
        n = snprintf(out, size, "%s/callia-picker/detect/%s", base, name);
    else if (home && home[0] == '/')
        n = snprintf(out, size, "%s/.local/share/callia-picker/detect/%s", home, name);
    else
        return false;
    return n > 0 && (size_t)n < size;
}

bool detect_ready(void)
{
    char path[PATH_MAX];
    for (int i = 0; i < PARTS; ++i)
        if (!part_path(path, sizeof path, parts[i].name) || access(path, R_OK) != 0)
            return false;
    return true;
}

/* The lock: who holds it is the one running. wait: until it's free. Return
   its fd, kept open until the process ends, or -1. */
static int lock_take(bool wait)
{
    char path[PATH_MAX];
    if (!part_path(path, sizeof path, "lock"))
        return -1;
    int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0)
        return -1;
    struct flock lock = {.l_type = F_WRLCK, .l_whence = SEEK_SET};
    int got;
    while ((got = fcntl(fd, wait ? F_SETLKW : F_SETLK, &lock)) != 0 && errno == EINTR)
        ;
    if (got == 0)
        return fd;
    close(fd);
    return -1;
}

static pid_t lock_holder(void)
{
    char path[PATH_MAX];
    if (!part_path(path, sizeof path, "lock"))
        return 0;
    int fd = open(path, O_RDWR | O_CLOEXEC);
    if (fd < 0)
        return 0;
    struct flock lock = {.l_type = F_WRLCK, .l_whence = SEEK_SET};
    pid_t holder = fcntl(fd, F_GETLK, &lock) == 0 && lock.l_type != F_UNLCK ? lock.l_pid : 0;
    close(fd);
    return holder;
}

/* The status file: "<state> <done> <total>[ <what went wrong>]". */
void detect_status(const char *state, long long done, long long total, const char *why)
{
    char path[PATH_MAX], temporary[PATH_MAX + 8];
    if (!part_path(path, sizeof path, "status"))
        return;
    snprintf(temporary, sizeof temporary, "%s.tmp", path);
    FILE *file = fopen(temporary, "w");
    if (!file)
        return;
    fprintf(file, "%s %lld %lld %s\n", state, done, total, why ? why : "");
    if (fclose(file) != 0 || rename(temporary, path) != 0)
        unlink(temporary);
}

/* Installing */

static pid_t run(char *const argv[], int out)
{
    pid_t pid = fork();
    if (pid == 0) {
        prctl(PR_SET_PDEATHSIG, SIGTERM); /* A stopped install stops its download. */
        int null = open("/dev/null", O_RDWR | O_CLOEXEC);
        if (null >= 0) {
            dup2(null, STDIN_FILENO);
            dup2(out >= 0 ? out : null, STDOUT_FILENO);
        }
        execvp(argv[0], argv);
        _exit(127);
    }
    return pid;
}

static int finished(pid_t pid)
{
    int status;
    if (pid < 0)
        return 127;
    while (waitpid(pid, &status, 0) < 0)
        if (errno != EINTR)
            return 127;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128;
}

static bool hash_is(const char *path, const char *expected)
{
    int ends[2];
    if (pipe2(ends, O_CLOEXEC) != 0)
        return false;
    char *argv[] = {"sha256sum", "-b", "--", (char *)path, NULL};
    pid_t pid = run(argv, ends[1]);
    close(ends[1]);
    char said[65] = "";
    size_t got = 0;
    for (ssize_t n; got < 64 && (n = read(ends[0], said + got, 64 - got)) > 0;)
        got += (size_t)n;
    close(ends[0]);
    return finished(pid) == 0 && got == 64 && strcmp(said, expected) == 0;
}

static long long file_size(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 ? (long long)st.st_size : 0;
}

/* The subject's model adds up four tensors of 800 MB in one go, all of them
   held until it has. Its file written again with each such Sum as Adds of
   two, they can go one by one: the same result, from 4.3 GB rather than 7.2.
   The file is a protobuf: ModelProto.graph (7), GraphProto.node (1), and
   NodeProto's input (1), output (2), name (3) and op_type (4). */

struct bytes {
    const unsigned char *at;
    size_t size;
};

static bool varint(const unsigned char **at, const unsigned char *end, uint64_t *value)
{
    *value = 0;
    for (int shift = 0; *at < end && shift < 64; shift += 7) {
        unsigned char byte = *(*at)++;
        *value |= (uint64_t)(byte & 127) << shift;
        if (byte < 128)
            return true;
    }
    return false;
}

/* The next field: its number, the whole of it and, with a length, what's in it. */
static bool field(const unsigned char **at, const unsigned char *end, int *number, struct bytes *whole, struct bytes *in)
{
    const unsigned char *start = *at;
    uint64_t key, value;
    if (start >= end || !varint(at, end, &key))
        return false;
    *in = (struct bytes){NULL, 0};
    switch (key & 7) {
    case 0:
        if (!varint(at, end, &value))
            return false;
        break;
    case 2:
        if (!varint(at, end, &value) || value > (uint64_t)(end - *at))
            return false;
        *in = (struct bytes){*at, (size_t)value};
        *at += value;
        break;
    case 1:
    case 5: {
        ptrdiff_t size = (key & 7) == 1 ? 8 : 4;
        if (end - *at < size)
            return false;
        *at += size;
        break;
    }
    default:
        return false;
    }
    *number = (int)(key >> 3);
    *whole = (struct bytes){start, (size_t)(*at - start)};
    return true;
}

static void put_field(FILE *out, int number, const void *data, size_t size)
{
    fputc(number << 3 | 2, out);
    size_t left = size;
    for (; left > 127; left >>= 7)
        fputc((int)(left & 127) | 128, out);
    fputc((int)left, out);
    fwrite(data, 1, size, out);
}

static bool put_node(FILE *out, struct bytes node)
{
    struct bytes inputs[8], whole, in, output = {0}, op = {0};
    int count = 0, number;
    const unsigned char *at = node.at, *end = at + node.size;
    while (field(&at, end, &number, &whole, &in)) {
        if (number == 1 && count < 8)
            inputs[count++] = in;
        else if (number == 2)
            output = in;
        else if (number == 4)
            op = in;
    }
    if (at != end)
        return false;
    if (op.size != 3 || memcmp(op.at, "Sum", 3) != 0 || count < 3 || count > 7 || output.size > 400) {
        put_field(out, 1, node.at, node.size);
        return true;
    }
    char sum[2][432];
    struct bytes so_far = inputs[0];
    for (int i = 1; i < count; ++i) {
        char name[432], *data = NULL;
        size_t size = 0;
        int length = snprintf(sum[i & 1], sizeof sum[0], "%.*s/sum%d", (int)output.size, (const char *)output.at, i);
        struct bytes to = i == count - 1 ? output : (struct bytes){(unsigned char *)sum[i & 1], (size_t)length};
        snprintf(name, sizeof name, "%.*s/add%d", (int)output.size, (const char *)output.at, i);
        FILE *add = open_memstream(&data, &size);
        if (!add)
            return false;
        put_field(add, 1, so_far.at, so_far.size);
        put_field(add, 1, inputs[i].at, inputs[i].size);
        put_field(add, 2, to.at, to.size);
        put_field(add, 3, name, strlen(name));
        put_field(add, 4, "Add", 3);
        bool ok = fclose(add) == 0;
        if (ok)
            put_field(out, 1, data, size);
        free(data);
        if (!ok)
            return false;
        so_far = to;
    }
    return true;
}

static bool split_sums(const char *from, const char *to)
{
    int fd = open(from, O_RDONLY | O_CLOEXEC);
    struct stat st;
    if (fd < 0 || fstat(fd, &st) != 0 || st.st_size <= 0) {
        if (fd >= 0)
            close(fd);
        return false;
    }
    size_t size = (size_t)st.st_size, graph_size = 0;
    void *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (map == MAP_FAILED)
        return false;
    FILE *out = fopen(to, "wbe");
    const unsigned char *at = map, *end = at + size;
    int number;
    struct bytes whole, in;
    bool ok = out != NULL;
    while (ok && field(&at, end, &number, &whole, &in)) {
        if (number != 7) {
            fwrite(whole.at, 1, whole.size, out);
            continue;
        }
        char *graph = NULL;
        FILE *inner = open_memstream(&graph, &graph_size);
        ok = inner != NULL;
        const unsigned char *node = in.at, *last = in.at + in.size;
        while (ok && field(&node, last, &number, &whole, &in)) {
            if (number == 1)
                ok = put_node(inner, in);
            else
                fwrite(whole.at, 1, whole.size, inner);
        }
        ok = ok && node == last;
        if (inner)
            ok = fclose(inner) == 0 && ok;
        if (ok)
            put_field(out, 7, graph, graph_size);
        free(graph);
    }
    ok = ok && at == end && !ferror(out);
    if (out)
        ok = fclose(out) == 0 && ok;
    munmap(map, size);
    return ok;
}

static bool install_part(const struct part *part, long long before, long long total, char *why, size_t size)
{
    char path[PATH_MAX], getting[PATH_MAX + 8];
    if (!part_path(path, sizeof path, part->name))
        return false;
    if (access(path, R_OK) == 0)
        return true;
    snprintf(getting, sizeof getting, "%s.part", path);
    if (file_size(getting) > part->size) /* Not of this version. */
        unlink(getting);
    if (file_size(getting) < part->size) {
        /* -C -: on from where a stopped one was. */
        char *argv[] = {"curl", "-fsSL", "--retry", "3", "--connect-timeout", "20", "--speed-limit", "1000",
                        "--speed-time", "30", "--proto", "=https", "--proto-redir", "=https", "-C", "-", "-o", getting, (char *)part->url, NULL};
        pid_t pid = run(argv, -1);
        int status = 0;
        while (pid > 0 && waitpid(pid, &status, WNOHANG) == 0) {
            detect_status("downloading", before + file_size(getting), total, NULL);
            usleep(250000);
        }
        int code = pid < 0 ? 127 : WIFEXITED(status) ? WEXITSTATUS(status) : 128;
        if (code) {
            snprintf(why, size, "%s",
                     code == 127 ? "Downloading needs curl, which isn't installed"
                     : code == 6 || code == 7 || code == 28 ? "The download stopped: there's no connection"
                     : code == 23 ? "The download couldn't be saved: is the disk full?"
                                  : "The download failed");
            return false;
        }
    }
    detect_status("downloading", before + part->size, total, NULL);
    if (!hash_is(getting, part->sha256)) {
        unlink(getting);
        snprintf(why, size, "The download wasn't what was expected, so it was deleted");
        return false;
    }
    if (part->member) {
        char inside[PATH_MAX + 16];
        snprintf(inside, sizeof inside, "%s.new", path);
        int out = open(inside, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0700);
        char *argv[] = {"tar", "-xzOf", getting, (char *)part->member, NULL};
        bool ok = out >= 0 && finished(run(argv, out)) == 0;
        if (out >= 0)
            ok = close(out) == 0 && ok;
        if (!ok || rename(inside, path) != 0) {
            unlink(inside);
            snprintf(why, size, "The download couldn't be unpacked");
            return false;
        }
        unlink(getting);
        return true;
    }
    if (strcmp(part->name, "subject.onnx") == 0) {
        char written[PATH_MAX + 16];
        snprintf(written, sizeof written, "%s.new", path);
        if (!split_sums(getting, written) || rename(written, path) != 0) {
            unlink(written);
            snprintf(why, size, "The download couldn't be saved: is the disk full?");
            return false;
        }
        unlink(getting);
        return true;
    }
    if (rename(getting, path) != 0) {
        snprintf(why, size, "The download couldn't be saved");
        return false;
    }
    return true;
}

static bool install(void)
{
    char why[160] = "The download failed";
#ifndef __x86_64__
    detect_status("error", 0, 0, "Detection only runs on 64-bit Intel and AMD processors");
    return false;
#endif
    long long total = 0, before = 0;
    for (int i = 0; i < PARTS; ++i)
        total += parts[i].size;
    for (int i = 0; i < PARTS; ++i) {
        if (!install_part(&parts[i], before, total, why, sizeof why)) {
            detect_status("error", 0, 0, why);
            fprintf(stderr, "callia-picker: detect: %s\n", why);
            return false;
        }
        before += parts[i].size;
    }
    return true;
}

static void uninstall(void)
{
    pid_t holder = lock_holder();
    if (holder > 0)
        kill(holder, SIGTERM);
    int fd = lock_take(true);
    char path[PATH_MAX], other[PATH_MAX + 8];
    for (int i = 0; i < PARTS; ++i) {
        if (!part_path(path, sizeof path, parts[i].name))
            continue;
        unlink(path);
        snprintf(other, sizeof other, "%s.part", path);
        unlink(other);
        snprintf(other, sizeof other, "%s.new", path);
        unlink(other);
    }
    if (part_path(path, sizeof path, "status"))
        unlink(path);
    if (fd >= 0)
        close(fd);
}

/* The models */

struct DetectModel {
    OrtSession *session;
    char *input, *output;
    bool subject;
};

static const OrtApi *ort;
static OrtEnv *environment;

static bool failed(OrtStatus *status)
{
    if (!status)
        return false;
    fprintf(stderr, "callia-picker: detect: %s\n", ort->GetErrorMessage(status));
    ort->ReleaseStatus(status);
    return true;
}

static bool runtime_open(void)
{
    if (environment)
        return true;
    char path[PATH_MAX];
    if (!part_path(path, sizeof path, parts[0].name))
        return false;
    void *library = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!library) {
        fprintf(stderr, "callia-picker: detect: %s\n", dlerror());
        return false;
    }
    const OrtApiBase *(*base)(void);
    *(void **)&base = dlsym(library, "OrtGetApiBase");
    ort = base ? base()->GetApi(API_VERSION) : NULL;
    if (!ort) {
        fprintf(stderr, "callia-picker: detect: this ONNX Runtime can't be used\n");
        return false;
    }
    return !failed(ort->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "callia-picker", &environment));
}

void detect_close(DetectModel *model)
{
    if (!model)
        return;
    if (model->session)
        ort->ReleaseSession(model->session);
    free(model->input);
    free(model->output);
    free(model);
    malloc_trim(0);
}

DetectModel *detect_open(bool subject)
{
    char path[PATH_MAX];
    if (!runtime_open() || !part_path(path, sizeof path, subject ? "subject.onnx" : "depth.onnx"))
        return NULL;
    DetectModel *model = calloc(1, sizeof *model);
    OrtSessionOptions *options = NULL;
    if (!model || failed(ort->CreateSessionOptions(&options)))
        goto fail;
    model->subject = subject;
    long cores = sysconf(_SC_NPROCESSORS_ONLN);
    int threads = cores > 8 ? (int)cores / 2 : cores > 2 ? 4 : 1; /* Half of them: the desktop has the rest. */
    if (threads > cores)
        threads = (int)cores;
    /* Without the arena, the memory goes back between pictures. */
    if (failed(ort->SetIntraOpNumThreads(options, threads)) || failed(ort->DisableCpuMemArena(options)) ||
        failed(ort->DisableMemPattern(options)) ||
        failed(ort->AddSessionConfigEntry(options, "session.intra_op.allow_spinning", "0")) ||
        failed(ort->CreateSession(environment, path, options, &model->session)))
        goto fail;
    OrtAllocator *allocator;
    char *name;
    if (failed(ort->GetAllocatorWithDefaultOptions(&allocator)) ||
        failed(ort->SessionGetInputName(model->session, 0, allocator, &name)))
        goto fail;
    model->input = strdup(name);
    allocator->Free(allocator, name);
    if (failed(ort->SessionGetOutputName(model->session, 0, allocator, &name)))
        goto fail;
    model->output = strdup(name);
    allocator->Free(allocator, name);
    ort->ReleaseSessionOptions(options);
    return model;
fail:
    if (options)
        ort->ReleaseSessionOptions(options);
    detect_close(model);
    return NULL;
}

/* One line of samples to another length, each a tent as wide as the step
   between them: smooth up, averaged down. */
static void resample(const float *from, int n, int step, float *to, int m, int to_step)
{
    double scale = (double)n / m, reach = scale > 1 ? scale : 1;
    for (int i = 0; i < m; ++i) {
        double middle = (i + 0.5) * scale - 0.5, sum = 0, weight = 0;
        for (int k = (int)ceil(middle - reach); k <= (int)floor(middle + reach); ++k) {
            double w = 1 - fabs(k - middle) / reach;
            if (w <= 0)
                continue;
            int at = k < 0 ? 0 : k >= n ? n - 1 : k;
            sum += w * from[(size_t)at * step];
            weight += w;
        }
        to[(size_t)i * to_step] = (float)(weight > 0 ? sum / weight : 0);
    }
}

static bool resize(const float *from, int w, int h, float *to, int tw, int th)
{
    float *middle = malloc((size_t)tw * h * sizeof *middle);
    if (!middle)
        return false;
    for (int y = 0; y < h; ++y)
        resample(from + (size_t)y * w, w, 1, middle + (size_t)y * tw, tw, 1);
    for (int x = 0; x < tw; ++x)
        resample(middle + x, h, tw, to + x, th, tw);
    free(middle);
    return true;
}

static int float_compare(const void *a, const void *b)
{
    float x = *(const float *)a, y = *(const float *)b;
    return x < y ? -1 : x > y;
}

/* The model over a picture (premultiplied RGBA), as w by h bytes: the
   subject's cover, or how near, 255 the nearest. NULL when it can't. */
unsigned char *detect_run(DetectModel *model, const unsigned char *rgba, int pw, int ph, int w, int h)
{
    int iw = SUBJECT_SIDE, ih = SUBJECT_SIDE;
    if (!model->subject) { /* Its own shape, the short side DEPTH_SIDE; a panorama is squeezed. */
        double aspect = fmin(2, fmax(0.5, (double)pw / ph));
        iw = (int)round(DEPTH_SIDE * fmax(1, aspect) / PATCH) * PATCH;
        ih = (int)round(DEPTH_SIDE * fmax(1, 1 / aspect) / PATCH) * PATCH;
    }
    static const float mean[3] = {0.485f, 0.456f, 0.406f}, deviation[3] = {0.229f, 0.224f, 0.225f};
    size_t pixels = (size_t)pw * ph, count = (size_t)iw * ih, out_count = (size_t)w * h;
    float *plane = malloc(pixels * sizeof *plane), *input = malloc(count * 3 * sizeof *input);
    float *result = malloc(out_count * sizeof *result), *sorted = NULL;
    unsigned char *out = malloc(out_count);
    OrtMemoryInfo *memory = NULL;
    OrtValue *in_value = NULL, *out_value = NULL;
    OrtTensorTypeAndShapeInfo *shape = NULL;
    bool ok = false;
    if (!plane || !input || !result || !out)
        goto done;
    for (int c = 0; c < 3; ++c) {
        for (size_t i = 0; i < pixels; ++i)
            plane[i] = (rgba[i * 4 + c] / 255.0f - mean[c]) / deviation[c];
        if (!resize(plane, pw, ph, input + count * c, iw, ih))
            goto done;
    }
    free(plane);
    plane = NULL;
    int64_t dims[4] = {1, 3, ih, iw};
    const char *inputs[] = {model->input}, *outputs[] = {model->output};
    if (failed(ort->CreateCpuMemoryInfo(OrtDeviceAllocator, OrtMemTypeDefault, &memory)) ||
        failed(ort->CreateTensorWithDataAsOrtValue(memory, input, count * 3 * sizeof *input, dims, 4,
                                                   ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &in_value)) ||
        failed(ort->Run(model->session, NULL, inputs, (const OrtValue *const *)&in_value, 1, outputs, 1, &out_value)) ||
        failed(ort->GetTensorTypeAndShape(out_value, &shape)))
        goto done;
    /* [1, (1,) height, width], of floats. */
    size_t rank;
    int64_t sides[8] = {0};
    ONNXTensorElementDataType type;
    float *data;
    if (failed(ort->GetDimensionsCount(shape, &rank)) || rank < 2 || rank > 8 ||
        failed(ort->GetDimensions(shape, sides, rank)) || failed(ort->GetTensorElementType(shape, &type)) ||
        type != ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT || failed(ort->GetTensorMutableData(out_value, (void **)&data)))
        goto done;
    int oh = (int)sides[rank - 2], ow = (int)sides[rank - 1];
    size_t got = (size_t)ow * (size_t)oh;
    if (!got)
        goto done;
    if (model->subject) {
        for (size_t i = 0; i < got; ++i)
            data[i] = 1 / (1 + expf(-data[i]));
    } else {
        /* From the farthest to the nearest, a stray hundredth at each end aside. */
        sorted = malloc(got * sizeof *sorted);
        if (!sorted)
            goto done;
        memcpy(sorted, data, got * sizeof *sorted);
        qsort(sorted, got, sizeof *sorted, float_compare);
        float lo = sorted[got / 100], hi = sorted[got - 1 - got / 100];
        for (size_t i = 0; i < got; ++i)
            data[i] = hi - lo > 1e-6f ? (data[i] - lo) / (hi - lo) : 0.5f;
    }
    if (!resize(data, ow, oh, result, w, h))
        goto done;
    for (size_t i = 0; i < out_count; ++i)
        out[i] = (unsigned char)(fminf(1, fmaxf(0, result[i])) * 255 + 0.5f);
    ok = true;
done:
    if (shape)
        ort->ReleaseTensorTypeAndShapeInfo(shape);
    if (out_value)
        ort->ReleaseValue(out_value);
    if (in_value)
        ort->ReleaseValue(in_value);
    if (memory)
        ort->ReleaseMemoryInfo(memory);
    free(plane);
    free(input);
    free(result);
    free(sorted);
    if (!ok) {
        free(out);
        out = NULL;
    }
    malloc_trim(0);
    return out;
}

static long memory_mb(const char *key)
{
    FILE *file = fopen("/proc/meminfo", "r");
    char line[128];
    long kb = -1;
    size_t length = strlen(key);
    while (file && kb < 0 && fgets(line, sizeof line, file))
        if (strncmp(line, key, length) == 0 && line[length] == ':')
            kb = strtol(line + length + 1, NULL, 10);
    if (file)
        fclose(file);
    return kb < 0 ? LONG_MAX : kb / 1024;
}

bool detect_subjects_fit(void)
{
    return memory_mb("MemTotal") >= SUBJECT_TOTAL_MB;
}

void detect_wait_for_memory(long long done, long long total)
{
    while (memory_mb("MemAvailable") < SUBJECT_MB) {
        detect_status("waiting", done, total, NULL);
        sleep(15);
    }
}

/* The command: detect [install | remove | FILE]. With nothing, every
   wallpaper without its maps; with a file, that one. */
int detect_main(const char *what)
{
    /* What started it blocks the signals it reads from a file, and that's
       inherited: a SIGTERM has to stop this one. */
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, NULL);
    char path[PATH_MAX];
    if (!part_path(path, sizeof path, "") || desk_mkdirs(path, 0700) != 0) {
        fprintf(stderr, "callia-picker: detect: can't make its folder\n");
        return 1;
    }
    if (what && strcmp(what, "remove") == 0) {
        uninstall();
        return 0;
    }
    bool installing = what && strcmp(what, "install") == 0;
    const char *file = what && what[0] == '/' ? what : NULL;
    if (what && !installing && !file)
        return 2;
    if (!installing && !detect_ready()) {
        fprintf(stderr, "callia-picker: detect: not installed (callia-picker detect install)\n");
        return 1;
    }
    if (lock_take(file != NULL) < 0)
        return 0; /* One's at it already. */
    if (installing && !install())
        return 1;
    setpriority(PRIO_PROCESS, 0, 19);
    FILE *score = fopen("/proc/self/oom_score_adj", "w");
    if (score) {
        fputs("1000", score);
        fclose(score);
    }
    int status = gallery_detect(file);
    detect_status("ready", 0, 0, NULL);
    return status;
}

/* Run the command apart from this process. */
int detect_spawn(const char *what)
{
    char self[PATH_MAX];
    ssize_t length = readlink("/proc/self/exe", self, sizeof self - 1);
    if (length <= 0)
        return errno;
    self[length] = 0;
    char *argv[6] = {self, "detect"};
    int n = 2;
    if (callia_config_directory)
        argv[n++] = "-d", argv[n++] = (char *)callia_config_directory;
    if (what)
        argv[n++] = (char *)what;
    return desk_spawn(argv, NULL, NULL);
}

/* Lua */

/* detection(): { state, done, total, why, size }. state: "none",
   "downloading" (done and total in bytes), "depths" then "working" (the
   subjects) or "waiting" (for their memory), in wallpapers, "ready", or "error" with why. */
static int detection(lua_State *L)
{
    char path[PATH_MAX], state[24] = "", why[160] = "";
    long long done = 0, total = 0;
    FILE *file = part_path(path, sizeof path, "status") ? fopen(path, "r") : NULL;
    if (file) {
        if (fscanf(file, "%23s %lld %lld %159[^\n]", state, &done, &total, why) < 1)
            state[0] = '\0';
        fclose(file);
    }
    bool ready = detect_ready(), running = lock_holder() > 0;
    const char *now = running && state[0] && strcmp(state, "error") != 0 && strcmp(state, "ready") != 0 ? state
                      : running ? (ready ? "working" : "downloading")
                      : ready   ? "ready"
                      : strcmp(state, "error") == 0 ? "error"
                                                    : "none";
    long long size = 0;
    for (int i = 0; i < PARTS; ++i)
        size += parts[i].size;
    lua_createtable(L, 0, 6);
    lua_pushstring(L, now);
    lua_setfield(L, -2, "state");
    lua_pushinteger(L, now == state ? done : 0);
    lua_setfield(L, -2, "done");
    lua_pushinteger(L, now == state ? total : 0);
    lua_setfield(L, -2, "total");
    lua_pushinteger(L, size);
    lua_setfield(L, -2, "size");
    lua_pushboolean(L, detect_subjects_fit());
    lua_setfield(L, -2, "subjects");
    if (strcmp(now, "error") == 0) {
        lua_pushstring(L, why[0] ? why : "The download failed");
        lua_setfield(L, -2, "why");
    }
    return 1;
}

/* detect(what): "install", "remove", "start" (what's missing), or "stop". */
static int detect(lua_State *L)
{
    static const char *const names[] = {"install", "remove", "start", "stop", NULL};
    int what = luaL_checkoption(L, 1, NULL, names);
    if (what == 3) {
        pid_t holder = lock_holder();
        if (holder > 0)
            kill(holder, SIGTERM);
        lua_pushboolean(L, holder > 0);
        return 1;
    }
    lua_pushboolean(L, detect_spawn(what == 2 ? NULL : names[what]) == 0);
    return 1;
}

void detect_lua(lua_State *L)
{
    static const luaL_Reg functions[] = {{"detection", detection}, {"detect", detect}, {NULL, NULL}};
    luaL_setfuncs(L, functions, 0);
}
