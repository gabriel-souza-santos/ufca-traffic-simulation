/*
 * nullability.h - anotações de nulidade para análise estática em C.
 *
 * Uso (o qualificador vem DEPOIS do '*'):
 *     char *NULLABLE find(const char *NONNULL key);
 *
 * NONNULL_ARGS / NONNULL_ALL_ARGS / RETURNS_NONNULL anotam a FUNÇÃO e são
 * a alternativa para o GCC, que não tem _Nonnull:
 *     void copy(char *NONNULL d, const char *NONNULL s) NONNULL_ARGS(1, 2);
 *
 * ATENÇÃO: esses três atributos permitem que o otimizador remova testes de
 * NULL. Defina NULLABILITY_NO_FUNC_ATTRS para desativá-los.
 */
#ifndef URBAN_TRAFFIC_NULLABILITY_H
#define URBAN_TRAFFIC_NULLABILITY_H

/* __has_feature e __has_attribute não existem em todos os compiladores. */
#ifdef __has_feature
#    if __has_feature(nullability)
#        define NULLABILITY_HAS_CLANG 1
#    endif
#endif
#ifndef NULLABILITY_HAS_CLANG
#    define NULLABILITY_HAS_CLANG 0
#endif

/* Qualificadores de ponteiro e regiões "não nulo por padrão". */
#if NULLABILITY_HAS_CLANG
#    define NONNULL              _Nonnull
#    define NULLABLE             _Nullable
#    define ASSUME_NONNULL_BEGIN _Pragma("clang assume_nonnull begin")
#    define ASSUME_NONNULL_END   _Pragma("clang assume_nonnull end")
#else
#    define NONNULL
#    define NULLABLE
#    define ASSUME_NONNULL_BEGIN
#    define ASSUME_NONNULL_END
#endif

#endif /* URBAN_TRAFFIC_NULLABILITY_H */
