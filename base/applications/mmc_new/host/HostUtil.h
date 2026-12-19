/*
 * PROJECT:     ReactOS Management Console
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Small growable containers for the host (no exceptions; every failure is reported)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#pragma once

/* A growable array of bytes */
class CByteBuf
{
public:
    CByteBuf() : m_pData(NULL), m_Size(0), m_Capacity(0) { }
    ~CByteBuf() { free(m_pData); }

    BYTE *Data() { return m_pData; }
    const BYTE *Data() const { return m_pData; }
    SIZE_T Size() const { return m_Size; }

    void Clear() { m_Size = 0; }

    BOOL Reserve(SIZE_T Capacity)
    {
        if (Capacity <= m_Capacity)
            return TRUE;

        SIZE_T NewCapacity = m_Capacity ? m_Capacity : 64;
        while (NewCapacity < Capacity)
        {
            if (NewCapacity > ((SIZE_T)-1) / 2)
                return FALSE;
            NewCapacity *= 2;
        }

        BYTE *pNew = (BYTE *)realloc(m_pData, NewCapacity);
        if (pNew == NULL)
            return FALSE;

        m_pData = pNew;
        m_Capacity = NewCapacity;
        return TRUE;
    }

    /* New bytes are not initialized */
    BOOL SetSize(SIZE_T Size)
    {
        if (!Reserve(Size))
            return FALSE;
        m_Size = Size;
        return TRUE;
    }

    BOOL Append(BYTE b)
    {
        if (!Reserve(m_Size + 1))
            return FALSE;
        m_pData[m_Size++] = b;
        return TRUE;
    }

    BOOL Assign(const BYTE *pData, SIZE_T Size)
    {
        if (!SetSize(Size))
            return FALSE;
        if (Size)
            memcpy(m_pData, pData, Size);
        return TRUE;
    }

    BOOL Assign(const CByteBuf &Other) { return Assign(Other.m_pData, Other.m_Size); }

private:
    BYTE *m_pData;
    SIZE_T m_Size;
    SIZE_T m_Capacity;

    CByteBuf(const CByteBuf &);
    CByteBuf &operator=(const CByteBuf &);
};

/* A growable array of pointers */
template<class T>
class CPtrVec
{
public:
    CPtrVec() : m_pData(NULL), m_Count(0), m_Capacity(0) { }
    ~CPtrVec() { free(m_pData); }

    SIZE_T Count() const { return m_Count; }
    T *At(SIZE_T i) const { return m_pData[i]; }

    BOOL Add(T *p)
    {
        if (m_Count == m_Capacity)
        {
            SIZE_T NewCapacity = m_Capacity ? m_Capacity * 2 : 8;
            T **pNew = (T **)realloc(m_pData, NewCapacity * sizeof(T *));
            if (pNew == NULL)
                return FALSE;
            m_pData = pNew;
            m_Capacity = NewCapacity;
        }
        m_pData[m_Count++] = p;
        return TRUE;
    }

    void Clear() { m_Count = 0; }

    /* Removes the first occurrence; keeps the order. FALSE when it is not there. */
    BOOL Remove(T *p)
    {
        for (SIZE_T i = 0; i < m_Count; i++)
        {
            if (m_pData[i] == p)
            {
                for (SIZE_T j = i + 1; j < m_Count; j++)
                    m_pData[j - 1] = m_pData[j];
                m_Count--;
                return TRUE;
            }
        }
        return FALSE;
    }

private:
    T **m_pData;
    SIZE_T m_Count;
    SIZE_T m_Capacity;

    CPtrVec(const CPtrVec &);
    CPtrVec &operator=(const CPtrVec &);
};
