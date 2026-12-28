#include "object.h"
#include "error.h"
#include <stdlib.h>
#include <string.h>

static char *copy_name(const char *s, int len) {
    if (len < 0) len = 0;
    char *out = malloc((size_t)len + 1);
    if (!out) {
        cp_report("Error: out of memory allocating object\n");
        cp_abort();
    }
    if (len > 0 && s) memcpy(out, s, (size_t)len);
    out[len] = '\0';
    return out;
}

ClassObj *cp_class_new(const char *name, int name_len, ClassObj *parent) {
    ClassObj *k = calloc(1, sizeof(ClassObj));
    if (!k) {
        cp_report("Error: out of memory allocating class\n");
        cp_abort();
    }
    k->refs = 1;
    k->name = copy_name(name, name_len);
    k->name_len = name_len;
    k->parent = parent;
    cp_class_retain(parent);
    return k;
}

void cp_class_retain(ClassObj *klass) {
    if (klass) klass->refs++;
}

void cp_class_release(ClassObj *klass) {
    if (!klass) return;
    if (--klass->refs > 0) return;
    for (int i = 0; i < klass->method_count; i++) {
        free(klass->methods[i].name);
        value_free(klass->methods[i].fn);
    }
    free(klass->methods);
    for (int i = 0; i < klass->attr_count; i++) {
        free(klass->attrs[i].name);
        value_free(klass->attrs[i].value);
    }
    free(klass->attrs);
    cp_class_release(klass->parent);
    free(klass->name);
    free(klass);
}

void cp_class_add_method(ClassObj *klass, const char *name, int name_len,
                         Value fn, int is_static) {
    if (!klass) { value_free(fn); return; }
    if (klass->method_count >= klass->method_cap) {
        int next = klass->method_cap ? klass->method_cap * 2 : 4;
        MethodEntry *grown = realloc(klass->methods,
                                     sizeof(MethodEntry) * (size_t)next);
        if (!grown) {
            value_free(fn);
            cp_report("Error: out of memory growing class methods\n");
            cp_abort();
        }
        klass->methods = grown;
        klass->method_cap = next;
    }
    MethodEntry *m = &klass->methods[klass->method_count++];
    m->name = copy_name(name, name_len);
    m->name_len = name_len;
    m->fn = fn;
    m->is_static = is_static ? 1 : 0;
}

MethodEntry *cp_class_find_own_method(ClassObj *klass, const char *name,
                                      int name_len) {
    if (!klass || !name) return NULL;
    for (int i = 0; i < klass->method_count; i++) {
        MethodEntry *m = &klass->methods[i];
        if (m->name_len == name_len &&
            memcmp(m->name, name, (size_t)name_len) == 0)
            return m;
    }
    return NULL;
}

MethodEntry *cp_class_find_method(ClassObj *klass, const char *name,
                                  int name_len, ClassObj **owner_out) {
    for (ClassObj *cur = klass; cur; cur = cur->parent) {
        MethodEntry *m = cp_class_find_own_method(cur, name, name_len);
        if (m) {
            if (owner_out) *owner_out = cur;
            return m;
        }
    }
    if (owner_out) *owner_out = NULL;
    return NULL;
}

AttrEntry *cp_class_find_own_attr(ClassObj *klass, const char *name,
                                  int name_len) {
    if (!klass || !name) return NULL;
    for (int i = 0; i < klass->attr_count; i++) {
        AttrEntry *a = &klass->attrs[i];
        if (a->name_len == name_len &&
            memcmp(a->name, name, (size_t)name_len) == 0)
            return a;
    }
    return NULL;
}

AttrEntry *cp_class_find_attr(ClassObj *klass, const char *name,
                              int name_len, ClassObj **owner_out) {
    for (ClassObj *cur = klass; cur; cur = cur->parent) {
        AttrEntry *a = cp_class_find_own_attr(cur, name, name_len);
        if (a) {
            if (owner_out) *owner_out = cur;
            return a;
        }
    }
    if (owner_out) *owner_out = NULL;
    return NULL;
}

void cp_class_add_attr(ClassObj *klass, const char *name, int name_len,
                       Value value, int is_field) {
    if (!klass) { value_free(value); return; }
    if (klass->attr_count >= klass->attr_cap) {
        int next = klass->attr_cap ? klass->attr_cap * 2 : 4;
        AttrEntry *grown = realloc(klass->attrs,
                                   sizeof(AttrEntry) * (size_t)next);
        if (!grown) {
            value_free(value);
            cp_report("Error: out of memory growing class attributes\n");
            cp_abort();
        }
        klass->attrs = grown;
        klass->attr_cap = next;
    }
    AttrEntry *a = &klass->attrs[klass->attr_count++];
    a->name = copy_name(name, name_len);
    a->name_len = name_len;
    a->value = value;
    a->is_field = is_field ? 1 : 0;
}

void cp_class_set_attr(ClassObj *klass, const char *name, int name_len,
                       Value value) {
    if (!klass) { value_free(value); return; }
    AttrEntry *a = cp_class_find_own_attr(klass, name, name_len);
    if (a) {
        value_free(a->value);
        a->value = value;
        a->is_field = 0;
        return;
    }
    cp_class_add_attr(klass, name, name_len, value, 0);
}

Instance *cp_instance_new(ClassObj *klass) {
    Instance *inst = calloc(1, sizeof(Instance));
    if (!inst) {
        cp_report("Error: out of memory allocating instance\n");
        cp_abort();
    }
    inst->refs = 1;
    inst->klass = klass;
    cp_class_retain(klass);
    return inst;
}

void cp_instance_retain(Instance *inst) {
    if (inst) inst->refs++;
}

void cp_instance_release(Instance *inst) {
    if (!inst) return;
    if (--inst->refs > 0) return;
    for (int i = 0; i < inst->field_count; i++) {
        free(inst->fields[i].name);
        value_free(inst->fields[i].value);
    }
    free(inst->fields);
    cp_class_release(inst->klass);
    free(inst);
}

Value *cp_instance_get_field(Instance *inst, const char *name, int name_len) {
    if (!inst || !name) return NULL;
    for (int i = 0; i < inst->field_count; i++) {
        FieldEntry *f = &inst->fields[i];
        if (f->name_len == name_len &&
            memcmp(f->name, name, (size_t)name_len) == 0)
            return &f->value;
    }
    return NULL;
}

void cp_instance_remove_field(Instance *inst, const char *name, int name_len) {
    if (!inst || !name) return;
    for (int i = 0; i < inst->field_count; i++) {
        FieldEntry *f = &inst->fields[i];
        if (f->name_len == name_len &&
            memcmp(f->name, name, (size_t)name_len) == 0) {
            free(f->name);
            value_free(f->value);
            if (i + 1 < inst->field_count)
                memmove(&inst->fields[i], &inst->fields[i + 1],
                        sizeof(FieldEntry) * (size_t)(inst->field_count - i - 1));
            inst->field_count--;
            return;
        }
    }
}

void cp_instance_set_field_take(Instance *inst, const char *name, int name_len,
                                Value value) {
    if (!inst) { value_free(value); return; }
    Value *slot = cp_instance_get_field(inst, name, name_len);
    if (slot) {
        value_free(*slot);
        *slot = value;
        return;
    }
    if (inst->field_count >= inst->field_cap) {
        int next = inst->field_cap ? inst->field_cap * 2 : 4;
        FieldEntry *grown = realloc(inst->fields,
                                    sizeof(FieldEntry) * (size_t)next);
        if (!grown) {
            value_free(value);
            cp_report("Error: out of memory growing instance fields\n");
            cp_abort();
        }
        inst->fields = grown;
        inst->field_cap = next;
    }
    FieldEntry *f = &inst->fields[inst->field_count++];
    f->name = copy_name(name, name_len);
    f->name_len = name_len;
    f->value = value;
}

void cp_instance_set_field_copy(Instance *inst, const char *name, int name_len,
                                Value value) {
    cp_instance_set_field_take(inst, name, name_len, value_copy(value));
}

BoundMethod *cp_bound_method_new(Value fn, Value self, ClassObj *owner,
                                 int is_unbound, const char *name, int name_len) {
    BoundMethod *bm = calloc(1, sizeof(BoundMethod));
    if (!bm) {
        cp_report("Error: out of memory allocating bound method\n");
        cp_abort();
    }
    bm->refs = 1;
    bm->fn = value_copy(fn);
    bm->self = is_unbound ? value_nil() : value_copy(self);
    bm->owner = owner;
    bm->is_unbound = is_unbound ? 1 : 0;
    bm->name = copy_name(name, name_len);
    bm->name_len = name_len;
    cp_class_retain(owner);
    return bm;
}

void cp_bound_method_retain(BoundMethod *bm) {
    if (bm) bm->refs++;
}

void cp_bound_method_release(BoundMethod *bm) {
    if (!bm) return;
    if (--bm->refs > 0) return;
    value_free(bm->fn);
    value_free(bm->self);
    cp_class_release(bm->owner);
    free(bm->name);
    free(bm);
}

PropertyObj *cp_property_new(Value getter, Value setter) {
    PropertyObj *p = calloc(1, sizeof(PropertyObj));
    if (!p) {
        cp_report("Error: out of memory allocating property\n");
        cp_abort();
    }
    p->refs = 1;
    p->getter = getter;
    p->setter = setter;
    return p;
}

void cp_property_retain(PropertyObj *prop) {
    if (prop) prop->refs++;
}

void cp_property_release(PropertyObj *prop) {
    if (!prop) return;
    if (--prop->refs > 0) return;
    value_free(prop->getter);
    value_free(prop->setter);
    free(prop);
}

Value value_property(PropertyObj *prop) {
    Value v;
    memset(&v, 0, sizeof v);
    v.type = VAL_PROPERTY;
    v.prop = prop;
    cp_property_retain(prop);
    return v;
}

Value value_class(ClassObj *klass) {
    Value v;
    memset(&v, 0, sizeof v);
    v.type = VAL_CLASS;
    v.klass = klass;
    cp_class_retain(klass);
    return v;
}

Value value_instance(Instance *inst) {
    Value v;
    memset(&v, 0, sizeof v);
    v.type = VAL_INSTANCE;
    v.inst = inst;
    cp_instance_retain(inst);
    return v;
}

Value value_bound_method(BoundMethod *bm) {
    Value v;
    memset(&v, 0, sizeof v);
    v.type = VAL_BOUND_METHOD;
    v.bound = bm;
    cp_bound_method_retain(bm);
    return v;
}
