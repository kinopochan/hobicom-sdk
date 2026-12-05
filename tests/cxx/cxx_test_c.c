/* cxx_test_c.c -- cxx_test.cpp と一緒に組む C のファイル (build.sh が C として組むか) */
int c_side_add(int a, int b)
{
#ifdef __cplusplus
    return -1;                                    /* C++ として組まれたら間違い */
#else
    return a + b;
#endif
}
