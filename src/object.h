#ifndef CPLUS_OBJECT_H
#define CPLUS_OBJECT_H

#include "env.h"

typedef struct ClassObj ClassObj;
typedef struct Instance Instance;
typedef struct BoundMethod BoundMethod;
typedef struct PropertyObj PropertyObj;

typedef struct {
    char *name;
    int name_len;
    Value fn;                 /* VAL_FUNC atau VAL_VM_FUNC milik class */
    int is_static;
} MethodEntry;

typedef struct {
    char *name;
    int name_len;
    Value value;              /* default field atau class attr/descriptor */
    int is_field;             /* 1: default instance field, 0: shared attr */
} AttrEntry;

struct ClassObj {
    int refs;
    char *name;
    int name_len;
    ClassObj *parent;
    MethodEntry *methods;
    int method_count;
    int method_cap;
    AttrEntry *attrs;
    int attr_count;
    int attr_cap;
};

struct PropertyObj {
    int refs;
    Value getter;
    Value setter;             /* nil bila tanpa setter */
};

typedef struct {
    char *name;
    int name_len;
    Value value;
} FieldEntry;

struct Instance {
    int refs;
    ClassObj *klass;
    FieldEntry *fields;
    int field_count;
    int field_cap;
};

struct BoundMethod {
    int refs;
    Value fn;                 /* borrowed reference disimpan sebagai copy */
    Value self;               /* nil bila unbound */
    ClassObj *owner;          /* defining class */
    int is_unbound;
    char *name;               /* nama method untuk print/diagnostik */
    int name_len;
};

ClassObj *cp_class_new(const char *name, int name_len, ClassObj *parent);
void cp_class_retain(ClassObj *klass);
void cp_class_release(ClassObj *klass);
void cp_class_add_method(ClassObj *klass, const char *name, int name_len,
                         Value fn, int is_static);   /* mengambil kepemilikan fn */
MethodEntry *cp_class_find_own_method(ClassObj *klass, const char *name,
                                      int name_len);
MethodEntry *cp_class_find_method(ClassObj *klass, const char *name,
                                  int name_len, ClassObj **owner_out);
void cp_class_add_attr(ClassObj *klass, const char *name, int name_len,
                       Value value, int is_field);   /* mengambil kepemilikan value */
void cp_class_set_attr(ClassObj *klass, const char *name, int name_len,
                       Value value);                 /* assignment runtime */
AttrEntry *cp_class_find_own_attr(ClassObj *klass, const char *name,
                                  int name_len);
AttrEntry *cp_class_find_attr(ClassObj *klass, const char *name,
                              int name_len, ClassObj **owner_out);

Instance *cp_instance_new(ClassObj *klass);
void cp_instance_retain(Instance *inst);
void cp_instance_release(Instance *inst);
Value *cp_instance_get_field(Instance *inst, const char *name, int name_len);
void cp_instance_remove_field(Instance *inst, const char *name, int name_len);
void cp_instance_set_field_take(Instance *inst, const char *name, int name_len,
                                Value value);
void cp_instance_set_field_copy(Instance *inst, const char *name, int name_len,
                                Value value);

BoundMethod *cp_bound_method_new(Value fn, Value self, ClassObj *owner,
                                 int is_unbound, const char *name, int name_len);
void cp_bound_method_retain(BoundMethod *bm);
void cp_bound_method_release(BoundMethod *bm);

PropertyObj *cp_property_new(Value getter, Value setter);
void cp_property_retain(PropertyObj *prop);
void cp_property_release(PropertyObj *prop);

Value value_class(ClassObj *klass);
Value value_instance(Instance *inst);
Value value_bound_method(BoundMethod *bm);
Value value_property(PropertyObj *prop);

#endif
