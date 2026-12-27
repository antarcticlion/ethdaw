#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace ethdaw {

class JsonValue {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    using Array = std::vector<JsonValue>;
    using Object = std::map<std::string, JsonValue>;

    JsonValue() : type_(Type::Null) {}
    JsonValue(std::nullptr_t) : type_(Type::Null) {}
    JsonValue(bool b) : type_(Type::Bool), bool_val_(b) {}
    JsonValue(int v) : type_(Type::Number), num_val_(static_cast<double>(v)) {}
    JsonValue(int64_t v) : type_(Type::Number), num_val_(static_cast<double>(v)) {}
    JsonValue(uint32_t v) : type_(Type::Number), num_val_(static_cast<double>(v)) {}
    JsonValue(uint64_t v) : type_(Type::Number), num_val_(static_cast<double>(v)) {}
    JsonValue(double v) : type_(Type::Number), num_val_(v) {}
    JsonValue(const char* s) : type_(Type::String), str_val_(s ? s : "") {}
    JsonValue(std::string s) : type_(Type::String), str_val_(std::move(s)) {}
    JsonValue(Array a) : type_(Type::Array), arr_val_(std::move(a)) {}
    JsonValue(Object o) : type_(Type::Object), obj_val_(std::move(o)) {}

    static JsonValue makeArray() { return JsonValue(Array{}); }
    static JsonValue makeObject() { return JsonValue(Object{}); }

    Type type() const { return type_; }
    bool isNull() const { return type_ == Type::Null; }
    bool isBool() const { return type_ == Type::Bool; }
    bool isNumber() const { return type_ == Type::Number; }
    bool isString() const { return type_ == Type::String; }
    bool isArray() const { return type_ == Type::Array; }
    bool isObject() const { return type_ == Type::Object; }

    bool asBool(bool def = false) const { return isBool() ? bool_val_ : def; }
    double asDouble(double def = 0.0) const { return isNumber() ? num_val_ : def; }
    int64_t asInt64(int64_t def = 0) const { return isNumber() ? static_cast<int64_t>(num_val_) : def; }
    int asInt(int def = 0) const { return isNumber() ? static_cast<int>(num_val_) : def; }
    const std::string& asString() const { return str_val_; }
    std::string asStringOr(const std::string& def) const { return isString() ? str_val_ : def; }

    const Array& asArray() const { return arr_val_; }
    Array& asArray() { return arr_val_; }
    const Object& asObject() const { return obj_val_; }
    Object& asObject() { return obj_val_; }

    bool contains(const std::string& key) const {
        return isObject() && obj_val_.find(key) != obj_val_.end();
    }

    const JsonValue& at(const std::string& key) const {
        static const JsonValue kNull;
        if (!isObject()) return kNull;
        auto it = obj_val_.find(key);
        return (it != obj_val_.end()) ? it->second : kNull;
    }

    JsonValue& operator[](const std::string& key) {
        if (type_ != Type::Object) {
            type_ = Type::Object;
            obj_val_.clear();
        }
        return obj_val_[key];
    }

    void push_back(JsonValue v) {
        if (type_ != Type::Array) {
            type_ = Type::Array;
            arr_val_.clear();
        }
        arr_val_.push_back(std::move(v));
    }

    std::string dump(int indent = 2) const;
    static bool parse(const std::string& text, JsonValue& out, std::string& err);

private:
    Type type_ = Type::Null;
    bool bool_val_ = false;
    double num_val_ = 0.0;
    std::string str_val_;
    Array arr_val_;
    Object obj_val_;
};

} // namespace ethdaw
