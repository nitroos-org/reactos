'
' PROJECT:     NitroOS
' LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
' PURPOSE:     Test for values and arrays that script changes while they are in use
' COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
'

Option Explicit

Dim a, d(2), e, v, r, terminated, seen, s, big

big = String(200, "b")

' An element that is passed by reference keeps its array
Sub ReDimInCall(ByRef x)
    On Error Resume Next
    Err.Clear
    ReDim a(200)
    e = Err.Number
    x = x & "!"
End Sub

Sub PreserveInCall(ByRef x)
    On Error Resume Next
    Err.Clear
    ReDim Preserve a(5000)
    e = Err.Number
    x = x & "!"
End Sub

Sub EraseInCall(ByRef x)
    On Error Resume Next
    Err.Clear
    Erase a
    e = Err.Number
    x = x & "!"
End Sub

Sub AssignInCall(ByRef x)
    On Error Resume Next
    Err.Clear
    a = 5
    e = Err.Number
    x = x & "!"
End Sub

Sub Fill
    ReDim a(2)
    a(0) = big & "0"
    a(1) = big & "1"
    a(2) = big & "2"
End Sub

Fill
Call ReDimInCall(a(1))
Call ok(e = 10, "ReDim: error " & e)
Call ok(UBound(a) = 2, "ReDim: UBound " & UBound(a))
Call ok(a(1) = big & "1!", "ReDim: a(1) = " & a(1))
Fill
Call PreserveInCall(a(1))
Call ok(e = 10, "ReDim Preserve: error " & e)
Call ok(UBound(a) = 2, "ReDim Preserve: UBound " & UBound(a))
Call ok(a(1) = big & "1!", "ReDim Preserve: a(1) = " & a(1))
Fill
Call EraseInCall(a(1))
Call ok(e = 10, "Erase: error " & e)
Call ok(a(1) = big & "1!", "Erase: a(1) = " & a(1))
Fill
Call AssignInCall(a(1))
Call ok(e = 0, "Assignment: error " & e)
Call ok(IsArray(a), "Assignment: a is " & TypeName(a))
Call ok(a(1) = big & "1!", "Assignment: a(1) = " & a(1))

' The array is free again after the call
ReDim a(3)
Call ok(UBound(a) = 3, "UBound after the calls: " & UBound(a))
ReDim Preserve a(4)
Call ok(UBound(a) = 4, "UBound after ReDim Preserve: " & UBound(a))
Erase a
a = 5
Call ok(a = 5, "a = " & a)

' An element that is passed by value keeps the array, too
Function ByValue(ByVal x)
    On Error Resume Next
    Err.Clear
    ReDim a(200)
    e = Err.Number
    ByValue = x
End Function

Fill
r = ByValue(a(1))
Call ok(e = 10, "ByVal: error " & e)
Call ok(r = big & "1", "ByVal: " & r)
Call ok(UBound(a) = 2, "ByVal: UBound " & UBound(a))

' Operands and arguments that wait for another call
Function Grow
    On Error Resume Next
    ReDim a(200)
    Grow = "e" & Err.Number
    a(0) = "new"
End Function

Function GrowPreserve
    On Error Resume Next
    ReDim Preserve a(5000)
    GrowPreserve = "e" & Err.Number
    a(0) = "new"
End Function

Function EraseIt
    On Error Resume Next
    Erase a
    EraseIt = "e" & Err.Number
End Function

Function Two(x, y)
    Two = x & "," & y
End Function

Fill
r = a(0) & Grow()
Call ok(r = "newe10", "Operand, ReDim: " & r)
Fill
r = a(0) & GrowPreserve()
Call ok(r = "newe10", "Operand, ReDim Preserve: " & r)
Fill
r = a(0) & EraseIt()
Call ok(r = big & "0e10", "Operand, Erase: " & r)
Fill
r = Two(a(0), Grow())
Call ok(r = "new,e10", "Argument, ReDim: " & r)
Fill
r = Two(a(0), EraseIt())
Call ok(r = big & "0,e10", "Argument, Erase: " & r)
ReDim a(5)
Call ok(UBound(a) = 5, "UBound after the operators: " & UBound(a))

' Class_Terminate changes the variable that is assigned
Class Changer
    Public Name
    Private Sub Class_Terminate
        terminated = terminated & Name
        If IsObject(v) Then seen = "object" Else seen = TypeName(v)
        v = big & "terminate"
    End Sub
End Class

Class Eraser
    Public Name
    Private Sub Class_Terminate
        terminated = terminated & Name
        On Error Resume Next
        ReDim a(300)
        Erase a
        a = 7
    End Sub
End Class

Class Plain
    Public Value
    Public Items(2)
    Private Sub Class_Terminate
        terminated = terminated & "P"
    End Sub
End Class

terminated = ""
Set v = New Changer
v.Name = "1"
v = big & "assigned"
Call ok(terminated = "1", "Assignment: terminated " & terminated)
Call ok(seen = "String", "Assignment: seen " & seen)
Call ok(v = big & "terminate", "Assignment: v = " & v)

Set v = New Changer
Set v = Nothing
Call ok(seen = "object", "Set to Nothing: seen " & seen)
Call ok(v = big & "terminate", "Set to Nothing: v = " & v)

terminated = ""
ReDim a(2)
Set a(1) = New Eraser
a(1).Name = "2"
a(1) = big & "assigned"
Call ok(terminated = "2", "Element: terminated " & terminated)
Call ok(a = 7, "Element: a is " & TypeName(a))

terminated = ""
ReDim a(2)
Set a(0) = New Eraser
a(0).Name = "3"
Set a(1) = New Eraser
a(1).Name = "4"
a(2) = big
ReDim a(1)
Call ok(terminated = "34", "ReDim: terminated " & terminated)
Call ok(UBound(a) = 1, "ReDim: UBound " & UBound(a))

terminated = ""
ReDim a(2)
Set a(0) = New Eraser
a(0).Name = "5"
Set a(1) = New Eraser
a(1).Name = "6"
Erase a
Call ok(terminated = "56", "Erase: terminated " & terminated)

Class Viewer
    Private Sub Class_Terminate
        seen = seen & TypeName(a)
    End Sub
End Class

seen = ""
ReDim a(2)
Set a(1) = New Viewer
ReDim a(4)
Call ok(seen = "Empty", "ReDim: seen " & seen)
Call ok(UBound(a) = 4, "ReDim: UBound " & UBound(a))
seen = ""
Set a(1) = New Viewer
Erase a
Call ok(seen = "Empty", "Erase: seen " & seen)
Call ok(IsArray(a), "Erase: a is " & TypeName(a))

' Erase of a fixed array
Class Fixed
    Private Sub Class_Terminate
        terminated = terminated & "F"
        On Error Resume Next
        d(1) = big
        d(2) = big
    End Sub
End Class

terminated = ""
Set d(1) = New Fixed
d(2) = big & "2"
Erase d
Call ok(terminated = "F", "Erase of a fixed array: terminated " & terminated)
Call ok(IsEmpty(d(0)) And IsEmpty(d(1)) And IsEmpty(d(2)), "Erase of a fixed array: d(2) = " & TypeName(d(2)))
d(2) = "x"
Call ok(d(2) = "x", "Erase of a fixed array: d(2) = " & d(2))

' The members of an object that goes away
terminated = ""
Set v = New Plain
Set v.Value = New Plain
Set v.Items(0) = New Plain
Set v.Items(2) = New Plain
Set v = Nothing
Call ok(terminated = "PPPP", "Members: terminated " & terminated)

' A variable keeps its array while a loop reads it
Function LoopOver(What)
    Dim x
    LoopOver = ""
    For Each x In a
        LoopOver = LoopOver & Right(x, 1)
        If x = big & "0" Then
            On Error Resume Next
            Err.Clear
            Select Case What
                Case "ReDim"
                    ReDim a(5)
                Case "Erase"
                    Erase a
                Case "String"
                    a = "str"
                Case "Array"
                    a = Array(7, 8)
                Case "Filter"
                    a = Filter(a, "b2")
                Case "Nested"
                    For Each x In a
                        a = Empty
                        LoopOver = LoopOver & Right(x, 1)
                    Next
            End Select
            e = Err.Number
            On Error GoTo 0
        End If
    Next
End Function

Sub TestLoop(What, Expected, Items)
    Fill
    r = LoopOver(What)
    Call ok(e = Expected And r = Items, What & " in a loop: error " & e & ", loop " & r)
    Call ok(IsArray(a), What & " in a loop: a is " & TypeName(a))
    If IsArray(a) Then Call ok(UBound(a) = 2, What & " in a loop: UBound " & UBound(a))
End Sub

Call TestLoop("ReDim", 10, "012")
Call TestLoop("Erase", 10, "012")
Call TestLoop("String", 0, "012")
Call TestLoop("Array", 0, "012")
Call TestLoop("Filter", 0, "012")
Call TestLoop("Nested", 0, "001212")
a = "str"
Call ok(a = "str", "String after a loop: a is " & TypeName(a))

' A value that the variable does not take is released, the array stays
Class Member
    Private Sub Class_Terminate
        terminated = terminated & "M"
    End Sub
End Class

Sub ReleaseAfterLoop
    Dim x, n
    terminated = ""
    ReDim a(1)
    Set a(0) = New Member
    Set a(1) = New Member
    For Each x In a
        n = n + 1
        a = Array(New Member)
        Call ok(terminated = String(n, "M"), "Members in a loop: terminated " & terminated)
    Next
    x = Empty
    Call ok(n = 2, "Members in a loop: " & n)
    Call ok(terminated = "MM", "Members after a loop: terminated " & terminated)
    a = Empty
End Sub
Call ReleaseAfterLoop
Call ok(terminated = "MMMM", "Members after the array: terminated " & terminated)

' The variable of For and Next gets an object that ends in the step
Class One
    Public Default Property Get Value
        Value = 1
    End Property
    Private Sub Class_Terminate
        terminated = terminated & "O"
        If IsObject(v) Then seen = "object" Else seen = v
        v = 50
    End Sub
End Class

Dim turns
terminated = ""
turns = 0
For v = 1 To 3
    turns = turns + 1
    If turns < 3 Then Set v = New One
Next
Call ok(terminated = "O", "For and Next: terminated " & terminated)
Call ok(seen = 2, "For and Next: seen " & seen)
Call ok(v = 50, "For and Next: v = " & v)
Call ok(turns = 1, "For and Next: turns " & turns)

' Default properties that change what is being read
Class DefaultValue
    Public Default Property Get Value
        s = "x"
        v = Empty
        a = Empty
        Value = "d"
    End Property
End Class

Set v = New DefaultValue
r = v & "!"
Call ok(r = "d!", "Default property: " & r)

Function Item(ByVal First, ByVal Second)
    ReDim a(1)
    a(0) = big & First
    Set a(1) = New DefaultValue
    s = big & Second
End Function

Call Item("j", ",")
r = Join(a, s)
Call ok(r = big & "j" & big & ",d", "Join: " & r)
Call Item("j", "b")
r = Filter(a, s)
Call ok(UBound(r) = -1, "Filter: UBound " & UBound(r))
Call Item("j", "")
r = Replace(s, "b", a(1))
Call ok(r = "x", "Replace: " & r)
Call Item("j", "")
r = InStr(1, s, a(1))
Call ok(r = 0, "InStr: " & r)

Set v = New DefaultValue
s = "a-d-b"
r = Replace(s, v, "q")
Call ok(r = "x", "Replace of a changed string: " & r)
Set v = New DefaultValue
s = "a-d-b"
r = InStr(s, v)
Call ok(r = 0, "InStr in a changed string: " & r)

' With holds the object, not the array
Set v = New Plain
v.Value = "with"
ReDim a(1)
Set a(0) = v
v = Empty
With a(0)
    ReDim a(5)
    Call ok(UBound(a) = 5, "With: UBound " & UBound(a))
    Call ok(.Value = "with", "With: Value " & .Value)
End With

' A property assignment with a value that goes away meanwhile
Class Holder
    Private Stored
    Public Property Let Text(x)
        a = Empty
        v = Empty
        Stored = x
    End Property
    Public Property Get Text
        Text = Stored
    End Property
End Class

Dim h
Set h = New Holder
v = big & "let"
h.Text = v
Call ok(h.Text = big & "let", "Property Let: " & h.Text)
ReDim a(1)
a(1) = big & "let2"
h.Text = a(1)
Call ok(h.Text = big & "let2", "Property Let of an element: " & h.Text)

Set v = New Plain
Set v.Value = New Changer
v.Value.Name = "7"
terminated = ""
v.Value = big & "public"
Call ok(terminated = "7P", "Public variable: terminated " & terminated)

' Text that a lookahead captured behind the match
Dim re, m
Set re = New RegExp
re.Pattern = "a(?=(b+))"
Set m = re.Execute("xabbbbc")(0)
Call ok(m.Value = "a", "Lookahead: Value " & m.Value)
Call ok(m.Length = 1, "Lookahead: Length " & m.Length)
Call ok(m.SubMatches(0) = "", "Lookahead: SubMatches(0) " & m.SubMatches(0))
re.Pattern = "a(?=(" & big & "))"
Set m = re.Execute("a" & big & "c")(0)
Call ok(m.Value = "a", "Long lookahead: Value " & m.Value)
Call ok(m.SubMatches(0) = "", "Long lookahead: SubMatches(0) " & m.SubMatches(0))

Call reportSuccess()
