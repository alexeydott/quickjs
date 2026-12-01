/* Regression checks for the embedding API. */
#include <assert.h>
#include <string.h>
#include "quickjs.h"

int main(void)
{
    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    JSValue arg = JS_NewInt32(ctx, 7);
    JSValue arr = JS_NewFastArray(ctx, 1, &arg), *items;
    uint32_t count;
    int64_t length;
    size_t size, remaining;
    uint8_t *data;
    JSValue value, error, stack;
    const char *str;
    const char code[] = "throw Error('line')";

    assert(JS_GetFastArray(ctx, arr, &items, &count) && count == 1);
    assert(JS_VALUE_GET_INT(items[0]) == 7);
    assert(JS_GetPropertyLength(ctx, &length, arr) == 0 && length == 1);
    JS_FreeValue(ctx, arr);
    data = JS_WriteObject(ctx, &size, arg, 0);
    assert(data);
    data = js_realloc(ctx, data, size + 1);
    assert(data);
    data[size] = 0;
    value = JS_ReadObject2(ctx, data, size + 1, 0, &remaining);
    assert(JS_VALUE_GET_INT(value) == 7 && remaining == 1);
    js_free(ctx, data);
    JS_FreeValue(ctx, value);
    value = JS_Eval2(ctx, code, sizeof(code) - 1, "origin.js", JS_EVAL_TYPE_GLOBAL, 42);
    assert(JS_IsException(value));
    error = JS_GetException(ctx);
    stack = JS_GetPropertyStr(ctx, error, "stack");
    str = JS_ToCString(ctx, stack);
    assert(str && strstr(str, "origin.js:42"));
    JS_FreeCString(ctx, str);
    JS_FreeValue(ctx, stack);
    JS_FreeValue(ctx, error);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return 0;
}
