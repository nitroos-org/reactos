/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A small growable array for the MMC test programs
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

#include <stdlib.h>
#include <string.h>

/* no <new> in this tree: a placement form of our own (a distinct signature, so that it cannot clash) */
struct TVecPlace { void *p; };
inline void *operator new(size_t, TVecPlace place) { return place.p; }
inline void operator delete(void *, TVecPlace) { }

/* A small growable array for the mini-host and the tests. The elements are moved with memmove when it
 * grows, so they must be relocatable (plain data, pointers, CAtlString). */
template<typename T>
class TVec
{
public:
    TVec() : m_p(NULL), m_n(0), m_cap(0) { }
    ~TVec() { RemoveAll(); }

    size_t GetCount() const { return m_n; }
    T &operator[](size_t i) { return m_p[i]; }
    const T &operator[](size_t i) const { return m_p[i]; }
    T *GetData() { return m_p; }

    size_t Add(const T &t)
    {
        if (!Grow())
            return (size_t)-1;
        ::new (TVecPlace{(void *)(m_p + m_n)}) T(t);
        return m_n++;
    }

    size_t AddEmpty()
    {
        if (!Grow())
            return (size_t)-1;
        ::new (TVecPlace{(void *)(m_p + m_n)}) T();
        return m_n++;
    }

    void RemoveAt(size_t i)
    {
        m_p[i].~T();
        memmove((void *)(m_p + i), (const void *)(m_p + i + 1), (m_n - i - 1) * sizeof(T));
        m_n--;
    }

    void RemoveAll()
    {
        for (size_t i = 0; i < m_n; i++)
            m_p[i].~T();
        free(m_p);
        m_p = NULL;
        m_n = m_cap = 0;
    }

private:
    TVec(const TVec &);
    TVec &operator=(const TVec &);

    bool Grow()
    {
        if (m_n < m_cap)
            return true;
        size_t cap = m_cap ? m_cap * 2 : 8;
        T *p = (T *)realloc((void *)m_p, cap * sizeof(T));
        if (!p)
            return false;
        m_p = p;
        m_cap = cap;
        return true;
    }

    T     *m_p;
    size_t m_n;
    size_t m_cap;
};
