' CHECKERS.BAS - checkers against the computer.
'
' The rules are those of American checkers.  Black moves first.  A man
' moves one square diagonally forward.  A jump over a piece of the other
' color takes the piece.  A jump must be made when there is one, and the
' same piece goes on jumping while it can.  A man that reaches the far
' row becomes a king, which ends the move; a king moves and jumps
' backward as well.  The side that cannot move loses.  The game is a
' draw after 40 moves by each side with no jump and no move of a man.
'
' The program needs an EGA or VGA display.  With a mouse driver loaded
' the mouse picks squares and the lines of the panel too.

DEFINT A-Z

DECLARE FUNCTION CanStart (sq)
DECLARE FUNCTION Chase ()
DECLARE FUNCTION ChooseGame ()
DECLARE FUNCTION ChooseMove (side)
DECLARE FUNCTION Confirm (prompt$)
DECLARE FUNCTION Elapsed! ()
DECLARE FUNCTION Evaluate (side)
DECLARE FUNCTION GetKey ()
DECLARE FUNCTION HasJump (side)
DECLARE FUNCTION PanelKey ()
DECLARE FUNCTION Search (side, depth, alpha, beta, ply)
DECLARE SUB AddJump (jumps)
DECLARE SUB AnimateMove (ply, index)
DECLARE SUB ClearTargets ()
DECLARE SUB ComputerTurn ()
DECLARE SUB CountBoard ()
DECLARE SUB DrawBoard ()
DECLARE SUB DrawCell (row, col)
DECLARE SUB DrawEdge (row, col)
DECLARE SUB DrawPiece (centerX, centerY, piece)
DECLARE SUB DrawScreen ()
DECLARE SUB DrawSquare (sq)
DECLARE SUB DropSelection ()
DECLARE SUB Feedback (text$)
DECLARE SUB FinishMove (toSq, jumped, wasMan)
DECLARE SUB FlushKeys ()
DECLARE SUB GenMoves (side, ply)
DECLARE SUB InitMouse ()
DECLARE SUB InitScreen ()
DECLARE SUB InitTables ()
DECLARE SUB JumpFrom (sq, depth)
DECLARE SUB MakeMove (ply, index)
DECLARE SUB MakeSound (kind)
DECLARE SUB Mouse (ax, bx, cx, dx)
DECLARE SUB MoveCursor (rowStep, colStep)
DECLARE SUB MoveCursorTo (row, col)
DECLARE SUB NewBoard ()
DECLARE SUB NextStop (direction)
DECLARE SUB PanelLine (row, attr, text$)
DECLARE SUB Pause (seconds!)
DECLARE SUB PickOrPlace ()
DECLARE SUB PlayerTurn ()
DECLARE SUB PlayGame ()
DECLARE SUB PushHistory ()
DECLARE SUB RestoreHistory ()
DECLARE SUB SelectPiece (sq)
DECLARE SUB SetColor (attr, red, green, blue)
DECLARE SUB SetTargets ()
DECLARE SUB SetView ()
DECLARE SUB ShowChoice (row, label$, value$, active, remark$)
DECLARE SUB ShowCounts ()
DECLARE SUB ShowKeys ()
DECLARE SUB ShowNote (text$)
DECLARE SUB ShowState (text$)
DECLARE SUB StepPiece (fromSq, toSq)
DECLARE SUB TakeStep (sq)
DECLARE SUB UnmakeMove (ply, index)

' What a square of the board holds.  BLACKBIT and REDBIT are also the
' numbers of the two sides.
CONST BLACKBIT = 1, REDBIT = 2, KINGBIT = 4, OFFBOARD = 8
CONST BLACKMAN = 1, REDMAN = 2, BLACKKING = 5, REDKING = 6

' The computer's search.
CONST MAXPLY = 32, MAXMOVES = 48, MAXJUMPS = 9
CONST INFINITY = 30000, WINSCORE = 29000

' The game.
CONST MAXHISTORY = 200, DRAWPLIES = 80
CONST MARKLAST = 1, MARKTARGET = 2
CONST PANELWIDTH = 23

' The colors, as SetColor mixes them.
CONST CBACK = 0, CLIGHT = 1, CDARK = 2, CFRAME = 3
CONST CRED = 4, CREDLITE = 5, CREDDARK = 6
CONST CBLACK = 7, CBLACKDARK = 8, CLAST = 9
CONST CCURSOR = 10, CSELECT = 11, CTARGET = 12
CONST CTEXT = 13, CGOLD = 14, CBRIGHT = 15

' Keys, as GetKey gives them: 256 and up are the keys without a character.
CONST KEYUP = 328, KEYDOWN = 336, KEYLEFT = 331, KEYRIGHT = 333
CONST KEYHOME = 327, KEYPGUP = 329, KEYEND = 335, KEYPGDN = 337
CONST KEYBACKTAB = 271

' What GetKey gives for the mouse: a click of the left button, of the
' right one, and - from PanelKey - a click on the panel's Quit line.
CONST KEYCLICK = 600, KEYRCLICK = 601, KEYQUIT = 602

' The board.  Only the 32 dark squares are kept, in a list of 46 where a
' step of 4 or 5 is a diagonal move up the board and a step of -4 or -5
' one down, and where every step off the board lands on OFFBOARD:
'
'       37  38  39  40          row 7, Red's home row
'     32  33  34  35
'       28  29  30  31
'     23  24  25  26
'       19  20  21  22
'     14  15  16  17
'       10  11  12  13
'      5   6   7   8            row 0, Black's home row
DIM SHARED board(0 TO 45), sqList(1 TO 32), sqRow(0 TO 45), sqCol(0 TO 45)
DIM SHARED sqAt(0 TO 7, 0 TO 7), delta(1 TO 4)

' The moves of each ply of the search; ply 0 holds the moves of the
' position on the screen.  A move is its starting square and the squares
' the piece lands on: one for a plain move, one for each jump otherwise.
DIM SHARED mvCount(0 TO MAXPLY)
DIM SHARED mvFrom(0 TO MAXPLY, 1 TO MAXMOVES), mvJumps(0 TO MAXPLY, 1 TO MAXMOVES)
DIM SHARED mvStep(0 TO MAXPLY, 1 TO MAXMOVES, 1 TO MAXJUMPS)
DIM SHARED undoPiece(0 TO MAXPLY), undoTo(0 TO MAXPLY), undoScore(0 TO MAXPLY)
DIM SHARED undoTaken(0 TO MAXPLY, 1 TO MAXJUMPS)
DIM SHARED jumpPath(1 TO MAXJUMPS), jumpPly, jumpOpp, jumpFirst, jumpLast
DIM SHARED jumpStart, jumpMan
DIM SHARED pieceValue(0 TO 6, 0 TO 45), posScore, pieceCount
DIM SHARED rootOrder(1 TO MAXMOVES), chaseLead(1 TO 12), chaseOther(1 TO 12)
DIM SHARED killFrom(0 TO MAXPLY), killTo(0 TO MAXPLY)
DIM SHARED abortSearch, checkIn, nodeCount&, searchStart!, timeLimit!
DIM SHARED levelDepth(1 TO 3), levelTime!(1 TO 3), levelName$(1 TO 3)
DIM SHARED sideName$(1 TO 2)

' The game and the screen.
DIM SHARED human, computer, level, soundOn, gameAction, quietPlies, pliesPlayed
DIM SHARED histBoard(1 TO MAXHISTORY, 1 TO 32), histQuiet(1 TO MAXHISTORY)
DIM SHARED histCount
DIM SHARED screenMode, cellW, cellH, boardX, boardY, charH, panelCol
DIM SHARED pieceR, pieceLift, crownX(1 TO 7), crownY(1 TO 7)
DIM SHARED viewSq(0 TO 7, 0 TO 7), viewRow(0 TO 45), viewCol(0 TO 45)
DIM SHARED marks(0 TO 45), curRow, curCol, cursorOn, selSq
DIM SHARED cand(1 TO MAXMOVES), playStep, playDone, playMan
DIM SHARED standing$, noteDirty

' The mouse.  mouseCode holds the machine code that calls the mouse
' driver; clickX and clickY are where the last click was.
DIM SHARED mouseCode(0 TO 26), mouseOn, clickX, clickY

RANDOMIZE TIMER
InitTables

' The best graphics mode the display has: VGA, or else EGA.
ON ERROR GOTO NoSuchMode
screenMode = 12
SCREEN 12
IF modeFailed THEN
    modeFailed = 0
    screenMode = 9
    SCREEN 9
END IF
ON ERROR GOTO 0
IF modeFailed THEN
    PRINT "CHECKERS needs an EGA or VGA display."
    END
END IF
InitScreen
ON ERROR GOTO NoMouse
InitMouse
ON ERROR GOTO 0

human = BLACKBIT
level = 2
soundOn = 1
DO
    IF ChooseGame = 0 THEN EXIT DO
    PlayGame
LOOP UNTIL gameAction = 2

IF mouseOn THEN Mouse 0, 0, 0, 0
SCREEN 0
WIDTH 80, 25
COLOR 7, 0
CLS
SYSTEM

NoSuchMode:
    modeFailed = 1
    RESUME NEXT

' A QBasic that cannot run machine code: the game is played by keys.
NoMouse:
    mouseOn = 0
    RESUME NEXT

' The machine code InitMouse reads: it loads AX, BX, CX and DX from its
' four arguments, calls interrupt 33h and stores the registers back.
MouseData:
DATA &H8B55,&H56EC,&H8B57,&H0C76,&H048B,&H768B,&H8B0A,&H8B1C,&H0876
DATA &H0C8B,&H768B,&H8B06,&HCD14,&H8B33,&H0C76,&H0489,&H768B,&H890A
DATA &H8B1C,&H0876,&H0C89,&H768B,&H8906,&H5F14,&H5D5E,&H08CA,&H0000

SUB AddJump (jumps)
    ' The jump JumpFrom has followed to its end joins the list of moves.
    total = mvCount(jumpPly)
    IF total < MAXMOVES THEN
        total = total + 1
        mvCount(jumpPly) = total
        mvFrom(jumpPly, total) = jumpStart
        mvJumps(jumpPly, total) = jumps
        FOR i = 1 TO jumps
            mvStep(jumpPly, total, i) = jumpPath(i)
        NEXT
    END IF
END SUB

SUB AnimateMove (ply, index)
    ' A move of the list is played on the screen, a square at a time.
    here = mvFrom(ply, index)
    jumps = mvJumps(ply, index)
    wasMan = ((board(here) AND KINGBIT) = 0)
    steps = jumps
    IF steps = 0 THEN steps = 1
    FOR i = 1 TO steps
        IF i > 1 THEN Pause .3
        StepPiece here, mvStep(ply, index, i)
        here = mvStep(ply, index, i)
    NEXT
    FinishMove here, jumps > 0, wasMan
END SUB

FUNCTION CanStart (sq)
    ' True when a move of the player starts on the square.
    CanStart = 0
    FOR i = 1 TO mvCount(0)
        IF mvFrom(0, i) = sq THEN
            CanStart = -1
            EXIT FOR
        END IF
    NEXT
END FUNCTION

FUNCTION Chase
    ' With few pieces left, the side that is ahead gains by bringing its
    ' kings near the other side's pieces.  Counted for Black.
    Chase = 0
    IF posScore > 50 THEN
        lead = BLACKBIT
    ELSEIF posScore < -50 THEN
        lead = REDBIT
    ELSE
        EXIT FUNCTION
    END IF
    leaders = 0
    others = 0
    FOR i = 1 TO 32
        sq = sqList(i)
        piece = board(sq)
        IF piece THEN
            IF piece AND lead THEN
                IF piece AND KINGBIT THEN
                    leaders = leaders + 1
                    chaseLead(leaders) = sq
                END IF
            ELSE
                others = others + 1
                chaseOther(others) = sq
            END IF
        END IF
    NEXT
    pairs = leaders * others
    IF pairs = 0 THEN EXIT FUNCTION
    apart = 0
    FOR i = 1 TO leaders
        FOR j = 1 TO others
            rows = ABS(sqRow(chaseLead(i)) - sqRow(chaseOther(j)))
            cols = ABS(sqCol(chaseLead(i)) - sqCol(chaseOther(j)))
            IF cols > rows THEN rows = cols
            apart = apart + rows
        NEXT
    NEXT
    gain = ((7 * pairs - apart) * 4) \ pairs
    IF lead = REDBIT THEN gain = -gain
    Chase = gain
END FUNCTION

FUNCTION ChooseGame
    ' The opening screen, where the player picks a color and a level.
    ' Gives 0 when the player leaves with Esc.
    CLS
    COLOR CGOLD
    LOCATE 5, 33: PRINT "C H E C K E R S";
    COLOR CTEXT
    LOCATE 20, 27: PRINT "Up, Down      Select";
    LOCATE 21, 27: PRINT "Left, Right   Change";
    LOCATE 22, 27: PRINT "Enter         Start the game";
    LOCATE 23, 27: PRINT "Esc           Exit";
    choice = 1
    shown = 0
    DO
        IF shown <> human THEN
            DrawPiece 320, 9 * charH + charH \ 2, human
            shown = human
        END IF
        IF human = BLACKBIT THEN
            remark$ = "You move first."
        ELSE
            remark$ = "The computer moves first."
        END IF
        ShowChoice 14, "Play as", sideName$(human), choice = 1, remark$
        ShowChoice 16, "Level", levelName$(level), choice = 2, ""
        keyCode = GetKey
        IF keyCode = KEYCLICK THEN
            ' a click on a choice is the key that does the same
            textRow = clickY \ charH + 1
            textCol = clickX \ 8 + 1
            pieceY = 9 * charH + charH \ 2
            IF textRow = 14 OR textRow = 16 THEN
                IF textCol >= 22 AND textCol <= 50 THEN choice = (textRow - 12) \ 2
                IF textCol >= 33 AND textCol <= 35 THEN
                    keyCode = KEYLEFT
                ELSEIF textCol >= 36 AND textCol <= 50 THEN
                    keyCode = KEYRIGHT
                END IF
            ELSEIF textRow = 22 AND textCol >= 27 AND textCol <= 54 THEN
                keyCode = 13
            ELSEIF textRow = 23 AND textCol >= 27 AND textCol <= 54 THEN
                keyCode = 27
            ELSEIF ABS(clickX - 320) <= pieceR AND ABS(clickY - pieceY) <= pieceR THEN
                human = 3 - human
            END IF
        END IF
        SELECT CASE keyCode
        CASE KEYUP, KEYDOWN, 9
            choice = 3 - choice
        CASE KEYLEFT
            IF choice = 1 THEN
                human = 3 - human
            ELSE
                level = level - 1
                IF level < 1 THEN level = 3
            END IF
        CASE KEYRIGHT, 32
            IF choice = 1 THEN
                human = 3 - human
            ELSE
                level = level + 1
                IF level > 3 THEN level = 1
            END IF
        CASE 66                                 ' B
            human = BLACKBIT
        CASE 82                                 ' R
            human = REDBIT
        CASE 13
            ChooseGame = -1
            EXIT DO
        CASE 27
            ChooseGame = 0
            EXIT DO
        END SELECT
    LOOP
END FUNCTION

FUNCTION ChooseMove (side)
    ' The computer's pick among the moves of a side: the number of the
    ' move in the list of ply 0, or 0 when the side cannot move.  The
    ' search goes a ply deeper each round, best move of the last round
    ' first, until the level's depth or time is reached.
    GenMoves side, 0
    total = mvCount(0)
    IF total <= 1 THEN
        ChooseMove = total
        EXIT FUNCTION
    END IF
    CountBoard
    FOR i = 1 TO total
        rootOrder(i) = i
    NEXT
    ' a shuffle, so that equal moves are not always played the same way
    FOR i = total TO 2 STEP -1
        j = INT(RND * i) + 1
        SWAP rootOrder(i), rootOrder(j)
    NEXT
    nodeCount& = 0
    abortSearch = 0
    checkIn = 8
    searchStart! = TIMER
    timeLimit! = levelTime!(level)
    bestMove = rootOrder(1)
    ' the first move of each side needs no long thought
    deepest = levelDepth(level)
    IF pliesPlayed < 2 AND deepest > 2 + 2 * pliesPlayed THEN deepest = 2 + 2 * pliesPlayed
    FOR depth = 1 TO deepest
        low = -INFINITY
        bestAt = 0
        FOR j = 1 TO total
            MakeMove 0, rootOrder(j)
            score = -Search(3 - side, depth - 1, -INFINITY, -low, 1)
            UnmakeMove 0, rootOrder(j)
            IF abortSearch THEN EXIT FOR
            IF score > low THEN
                low = score
                bestAt = j
            END IF
        NEXT
        IF bestAt > 0 THEN
            bestMove = rootOrder(bestAt)
            FOR j = bestAt TO 2 STEP -1
                rootOrder(j) = rootOrder(j - 1)
            NEXT
            rootOrder(1) = bestMove
        END IF
        IF abortSearch THEN EXIT FOR
        ' a win or a loss that is certain needs no deeper look
        IF low > WINSCORE - 100 OR low < 100 - WINSCORE THEN EXIT FOR
        IF Elapsed! * 2 > timeLimit! THEN EXIT FOR
    NEXT
    ChooseMove = bestMove
END FUNCTION

SUB ClearTargets
    ' The marks on the squares the selected piece can go to come off.
    FOR i = 1 TO 32
        sq = sqList(i)
        IF marks(sq) AND MARKTARGET THEN
            marks(sq) = marks(sq) AND NOT MARKTARGET
            DrawSquare sq
        END IF
    NEXT
END SUB

SUB ComputerTurn
    ShowState "Computer is thinking."
    ShowNote ""
    began! = TIMER
    pick = ChooseMove(computer)
    ' on a fast machine the answer waits a moment
    DO
        passed! = TIMER - began!
        IF passed! < 0 THEN passed! = passed! + 86400
    LOOP WHILE passed! < .5
    ' the marks of the move before come off
    FOR i = 1 TO 32
        sq = sqList(i)
        IF marks(sq) THEN
            marks(sq) = 0
            DrawSquare sq
        END IF
    NEXT
    fromSq = mvFrom(0, pick)
    steps = mvJumps(0, pick)
    IF steps = 0 THEN steps = 1
    toSq = mvStep(0, pick, steps)
    marks(fromSq) = MARKLAST
    AnimateMove 0, pick
    marks(toSq) = MARKLAST
    DrawSquare toSq
END SUB

FUNCTION Confirm (question$)
    ' A question on the note line, with its two answers.  True for Yes:
    ' the Y key, or a click on the word.
    ShowNote question$ + "  Yes  No"
    yesCol = panelCol + LEN(question$) + 2
    answer = -1
    DO
        keyCode = GetKey
        SELECT CASE keyCode
        CASE 89
            answer = 1
        CASE 78, 27
            answer = 0
        CASE KEYCLICK
            textCol = clickX \ 8 + 1
            IF clickY \ charH + 1 = 10 THEN
                IF textCol >= yesCol - 1 AND textCol <= yesCol + 3 THEN answer = 1
                IF textCol >= yesCol + 4 AND textCol <= yesCol + 7 THEN answer = 0
            END IF
        END SELECT
    LOOP WHILE answer < 0
    ShowNote standing$
    Confirm = (answer = 1)
END FUNCTION

SUB CountBoard
    ' The score of the pieces on the board, for Black, and their number.
    posScore = 0
    pieceCount = 0
    FOR i = 1 TO 32
        sq = sqList(i)
        IF board(sq) THEN
            posScore = posScore + pieceValue(board(sq), sq)
            pieceCount = pieceCount + 1
        END IF
    NEXT
END SUB

SUB DrawBoard
    FOR row = 0 TO 7
        FOR col = 0 TO 7
            DrawCell row, col
        NEXT
    NEXT
END SUB

SUB DrawCell (row, col)
    ' One square of the board as the screen shows the board: row 0 is
    ' the top row, col 0 the left column.
    cellX = boardX + col * cellW
    cellY = boardY + row * cellH
    sq = viewSq(row, col)
    IF sq = 0 THEN
        LINE (cellX, cellY)-(cellX + cellW - 1, cellY + cellH - 1), CLIGHT, BF
    ELSE
        IF marks(sq) AND MARKLAST THEN plain = CLAST ELSE plain = CDARK
        LINE (cellX, cellY)-(cellX + cellW - 1, cellY + cellH - 1), plain, BF
        centerX = cellX + cellW \ 2
        centerY = cellY + cellH \ 2
        IF board(sq) THEN
            DrawPiece centerX, centerY, board(sq)
        ELSEIF marks(sq) AND MARKTARGET THEN
            CIRCLE (centerX, centerY), 5, CTARGET
            PAINT (centerX, centerY), CTARGET, CTARGET
        END IF
    END IF
    DrawEdge row, col
END SUB

SUB DrawEdge (row, col)
    ' The three lines just inside a square's edge, where the cursor and
    ' the mark of the selected piece are shown.
    cellX = boardX + col * cellW
    cellY = boardY + row * cellH
    sq = viewSq(row, col)
    IF sq = 0 THEN
        plain = CLIGHT
    ELSEIF marks(sq) AND MARKLAST THEN
        plain = CLAST
    ELSE
        plain = CDARK
    END IF
    outer = plain
    middle = plain
    inner = plain
    IF sq <> 0 AND sq = selSq THEN
        middle = CSELECT
        inner = CSELECT
    END IF
    IF cursorOn <> 0 AND row = curRow AND col = curCol THEN
        outer = CCURSOR
        middle = CCURSOR
        IF inner = plain THEN inner = CBACK
    END IF
    LINE (cellX, cellY)-(cellX + cellW - 1, cellY + cellH - 1), outer, B
    LINE (cellX + 1, cellY + 1)-(cellX + cellW - 2, cellY + cellH - 2), middle, B
    LINE (cellX + 2, cellY + 2)-(cellX + cellW - 3, cellY + cellH - 3), inner, B
END SUB

SUB DrawPiece (centerX, centerY, piece)
    ' A piece: a disk seen a little from above, with a ring for a man
    ' and a crown for a king.
    IF piece AND REDBIT THEN
        body = CRED
        shade = CREDDARK
        lite = CREDLITE
    ELSE
        body = CBLACK
        shade = CBLACKDARK
        lite = CTEXT
    END IF
    topY = centerY - pieceLift
    CIRCLE (centerX, centerY + pieceLift), pieceR, shade
    PAINT (centerX, centerY + pieceLift), shade, shade
    CIRCLE (centerX, topY), pieceR, body
    PAINT (centerX, topY), body, body
    CIRCLE (centerX, topY), pieceR - 4, lite
    IF piece AND KINGBIT THEN
        PSET (centerX + crownX(7), topY + crownY(7)), CFRAME
        FOR i = 1 TO 7
            LINE -(centerX + crownX(i), topY + crownY(i)), CFRAME
        NEXT
        PAINT (centerX, topY + crownY(1) \ 2), CGOLD, CFRAME
    ELSE
        CIRCLE (centerX, topY), pieceR \ 2, shade
    END IF
END SUB

SUB DrawScreen
    ' The whole playing screen: the board in its frame, and the panel.
    CLS
    frameH = (8 * cellH) \ cellW
    LINE (boardX - 8, boardY - frameH)-(boardX + 8 * cellW + 7, boardY + 8 * cellH + frameH - 1), CFRAME, BF
    LINE (boardX - 1, boardY - 1)-(boardX + 8 * cellW, boardY + 8 * cellH), CBACK, B
    DrawBoard
    PanelLine 2, CGOLD, "C H E C K E R S"
    ShowCounts
    PanelLine 7, CTEXT, "Level   " + levelName$(level)
    ShowKeys
END SUB

SUB DrawSquare (sq)
    DrawCell viewRow(sq), viewCol(sq)
END SUB

SUB DropSelection
    ' The selected piece is let go; every move is open again.
    oldSq = selSq
    selSq = 0
    ClearTargets
    IF oldSq <> 0 THEN DrawEdge viewRow(oldSq), viewCol(oldSq)
    FOR i = 1 TO mvCount(0)
        cand(i) = 1
    NEXT
END SUB

FUNCTION Elapsed!
    ' Seconds since the search began.
    passed! = TIMER - searchStart!
    IF passed! < 0 THEN passed! = passed! + 86400
    Elapsed! = passed!
END FUNCTION

FUNCTION Evaluate (side)
    ' What the position is worth to a side.  The pieces count for more
    ' as the board empties, so the side that is ahead likes to trade.
    score = posScore + (posScore * 4) \ pieceCount
    IF pieceCount <= 6 THEN score = score + Chase
    IF side = REDBIT THEN score = -score
    Evaluate = score
END FUNCTION

SUB Feedback (text$)
    ' A remark on the note line that stays until the next key.
    ShowNote text$
    noteDirty = 1
END SUB

SUB FinishMove (toSq, jumped, wasMan)
    ' The end of a move: a man on the far row is crowned, and the count
    ' toward a draw goes on or starts again.
    pliesPlayed = pliesPlayed + 1
    IF jumped <> 0 OR wasMan <> 0 THEN
        quietPlies = 0
    ELSE
        quietPlies = quietPlies + 1
    END IF
    crowned = 0
    IF board(toSq) = BLACKMAN AND toSq >= 37 THEN
        board(toSq) = BLACKKING
        crowned = 1
    ELSEIF board(toSq) = REDMAN AND toSq <= 8 THEN
        board(toSq) = REDKING
        crowned = 1
    END IF
    IF crowned THEN
        DrawSquare toSq
        MakeSound 3
    END IF
END SUB

SUB FlushKeys
    ' Keys pressed while the computer was thinking are dropped, and
    ' clicks of the mouse with the keys.
    DO WHILE INKEY$ <> ""
    LOOP
    IF mouseOn THEN
        Mouse 5, 0, 0, 0
        Mouse 5, 1, 0, 0
    END IF
END SUB

SUB GenMoves (side, ply)
    ' The moves of a side, into the list of a ply.  Plain moves are
    ' listed until the first jump is found; from there on only jumps.
    opp = 3 - side
    IF side = BLACKBIT THEN manFirst = 1 ELSE manFirst = 3
    total = 0
    jumping = 0
    FOR sq = 5 TO 40
        piece = board(sq)
        IF piece AND side THEN
            IF piece AND KINGBIT THEN
                first = 1
                last = 4
            ELSE
                first = manFirst
                last = manFirst + 1
            END IF
            canJump = 0
            FOR j = first TO last
                toSq = sq + delta(j)
                other = board(toSq)
                IF other = 0 THEN
                    IF jumping = 0 AND total < MAXMOVES THEN
                        total = total + 1
                        mvFrom(ply, total) = sq
                        mvJumps(ply, total) = 0
                        mvStep(ply, total, 1) = toSq
                    END IF
                ELSEIF other AND opp THEN
                    IF board(toSq + delta(j)) = 0 THEN canJump = 1
                END IF
            NEXT
            IF canJump THEN
                IF jumping = 0 THEN
                    jumping = 1
                    total = 0
                END IF
                mvCount(ply) = total
                jumpPly = ply
                jumpOpp = opp
                jumpFirst = first
                jumpLast = last
                jumpStart = sq
                jumpMan = ((piece AND KINGBIT) = 0)
                board(sq) = 0
                JumpFrom sq, 0
                board(sq) = piece
                total = mvCount(ply)
            END IF
        END IF
    NEXT
    mvCount(ply) = total
END SUB

FUNCTION HasJump (side)
    ' True when a piece of the side can jump.
    HasJump = 0
    opp = 3 - side
    IF side = BLACKBIT THEN
        ahead1 = 4
        ahead2 = 5
    ELSE
        ahead1 = -4
        ahead2 = -5
    END IF
    FOR sq = 5 TO 40
        piece = board(sq)
        IF piece AND side THEN
            IF board(sq + ahead1) AND opp THEN
                IF board(sq + ahead1 + ahead1) = 0 THEN
                    HasJump = -1
                    EXIT FUNCTION
                END IF
            END IF
            IF board(sq + ahead2) AND opp THEN
                IF board(sq + ahead2 + ahead2) = 0 THEN
                    HasJump = -1
                    EXIT FUNCTION
                END IF
            END IF
            IF piece AND KINGBIT THEN
                IF board(sq - ahead1) AND opp THEN
                    IF board(sq - ahead1 - ahead1) = 0 THEN
                        HasJump = -1
                        EXIT FUNCTION
                    END IF
                END IF
                IF board(sq - ahead2) AND opp THEN
                    IF board(sq - ahead2 - ahead2) = 0 THEN
                        HasJump = -1
                        EXIT FUNCTION
                    END IF
                END IF
            END IF
        END IF
    NEXT
END FUNCTION

FUNCTION GetKey
    ' Waits for a key or a click of the mouse.  Letters come back as
    ' capitals; a key without a character comes back as 256 plus its scan
    ' code.  A click comes back as KEYCLICK or KEYRCLICK, and clickX and
    ' clickY say where the click was.  The mouse pointer shows only
    ' during the wait, so nothing is ever drawn over the pointer.
    code = 0
    IF mouseOn THEN Mouse 1, 0, 0, 0
    DO
        keyText$ = INKEY$
        IF keyText$ <> "" THEN
            IF LEN(keyText$) = 2 THEN
                code = 256 + ASC(MID$(keyText$, 2))
            ELSE
                code = ASC(keyText$)
                IF code >= 97 AND code <= 122 THEN code = code - 32
            END IF
        ELSEIF mouseOn THEN
            ' function 5: the presses of a button since the last call,
            ' and where the last press was
            presses = 0
            Mouse 5, presses, clickX, clickY
            IF presses > 0 THEN
                code = KEYCLICK
            ELSE
                presses = 1
                Mouse 5, presses, clickX, clickY
                IF presses > 0 THEN code = KEYRCLICK
            END IF
        END IF
    LOOP WHILE code = 0
    IF mouseOn THEN Mouse 2, 0, 0, 0
    GetKey = code
END FUNCTION

SUB InitMouse
    ' Is there a mouse?  A mouse driver answers interrupt 33h.  With no
    ' driver the address of that interrupt is zero or leads to a lone
    ' return, and the interrupt must not be called.
    mouseOn = 0
    DEF SEG = 0
    vecOff& = PEEK(&HCC) + 256& * PEEK(&HCD)
    vecSeg& = PEEK(&HCE) + 256& * PEEK(&HCF)
    DEF SEG
    IF vecOff& = 0 AND vecSeg& = 0 THEN EXIT SUB
    DEF SEG = vecSeg&
    firstByte = PEEK(vecOff&)
    DEF SEG
    IF firstByte = &HCF THEN EXIT SUB
    RESTORE MouseData
    FOR i = 0 TO 26
        READ mouseCode(i)
    NEXT
    ' function 0 resets the driver and says whether a mouse is there
    found = 0
    Mouse found, 0, 0, 0
    IF found <> 0 THEN mouseOn = 1
END SUB

SUB InitScreen
    ' The sizes of the board for the screen mode, and the colors.
    cellW = 52
    boardX = 12
    panelCol = 57
    IF screenMode = 12 THEN
        cellH = 52
        boardY = 32
        charH = 16
        pieceR = 20
        pieceLift = 2
    ELSE
        ' 640 by 350: a square cell is fewer lines high
        cellH = 38
        boardY = 23
        charH = 14
        pieceR = 18
        pieceLift = 1
    END IF
    ' the outline of a king's crown, from the middle of the piece
    crownX(1) = -9: crownY(1) = 5
    crownX(2) = -11: crownY(2) = -6
    crownX(3) = -5: crownY(3) = 0
    crownX(4) = 0: crownY(4) = -8
    crownX(5) = 5: crownY(5) = 0
    crownX(6) = 11: crownY(6) = -6
    crownX(7) = 9: crownY(7) = 5
    FOR i = 1 TO 7
        crownY(i) = (crownY(i) * cellH) \ cellW
    NEXT
    SetColor CBACK, 3, 6, 12
    SetColor CLIGHT, 60, 54, 38
    SetColor CDARK, 10, 34, 10
    SetColor CFRAME, 26, 14, 6
    SetColor CRED, 52, 8, 8
    SetColor CREDLITE, 63, 34, 30
    SetColor CREDDARK, 30, 2, 4
    SetColor CBLACK, 16, 16, 18
    SetColor CBLACKDARK, 4, 4, 5
    SetColor CLAST, 30, 46, 14
    SetColor CCURSOR, 63, 60, 8
    SetColor CSELECT, 10, 58, 63
    SetColor CTARGET, 28, 63, 24
    SetColor CTEXT, 46, 46, 46
    SetColor CGOLD, 63, 50, 8
    SetColor CBRIGHT, 63, 63, 63
END SUB

SUB InitTables
    ' The squares of the board, the worth of a piece on each, and the
    ' three levels.
    count = 0
    FOR row = 0 TO 7
        FOR col = 0 TO 7
            IF (row + col) MOD 2 = 0 THEN
                sq = 5 + (row \ 2) * 9 + (row MOD 2) * 5 + col \ 2
                count = count + 1
                sqList(count) = sq
                sqRow(sq) = row
                sqCol(sq) = col
                sqAt(row, col) = sq
            END IF
        NEXT
    NEXT
    delta(1) = 4
    delta(2) = 5
    delta(3) = -4
    delta(4) = -5

    ' A man is worth 100 and more as it nears the far row; a man on its
    ' home row guards that row.  A king is worth 160, more in the middle
    ' of the board than at its edge.  Black's pieces count up and Red's
    ' count down.
    DIM manRow(0 TO 7)
    manRow(0) = 12
    manRow(1) = 0
    manRow(2) = 3
    manRow(3) = 6
    manRow(4) = 9
    manRow(5) = 14
    manRow(6) = 22
    manRow(7) = 0
    FOR i = 1 TO 32
        sq = sqList(i)
        row = sqRow(sq)
        col = sqCol(sq)
        IF col >= 2 AND col <= 5 THEN
            manPlace = 3
        ELSEIF col = 0 OR col = 7 THEN
            manPlace = -2
        ELSE
            manPlace = 0
        END IF
        IF row >= 2 AND row <= 5 AND col >= 2 AND col <= 5 THEN
            kingPlace = 8
        ELSEIF row = 0 OR row = 7 OR col = 0 OR col = 7 THEN
            kingPlace = -6
        ELSE
            kingPlace = 0
        END IF
        pieceValue(BLACKMAN, sq) = 100 + manRow(row) + manPlace
        pieceValue(REDMAN, sq) = -(100 + manRow(7 - row) + manPlace)
        pieceValue(BLACKKING, sq) = 160 + kingPlace
        pieceValue(REDKING, sq) = -(160 + kingPlace)
    NEXT

    ' A level is how many plies the computer looks ahead, and the most
    ' seconds a move may take; a slow machine stops at the seconds.
    levelName$(1) = "Easy  "
    levelDepth(1) = 2
    levelTime!(1) = 5
    levelName$(2) = "Normal"
    levelDepth(2) = 4
    levelTime!(2) = 6
    levelName$(3) = "Hard  "
    levelDepth(3) = 12
    levelTime!(3) = 8
    sideName$(BLACKBIT) = "Black"
    sideName$(REDBIT) = "Red  "
END SUB

SUB JumpFrom (sq, depth)
    ' Follows every jump of the piece GenMoves took off jumpStart, now
    ' on sq with "depth" jumps made.  A piece jumped over is off the
    ' board while the jumps after it are looked for.
    found = 0
    IF depth < MAXJUMPS THEN
        FOR j = jumpFirst TO jumpLast
            overSq = sq + delta(j)
            IF board(overSq) AND jumpOpp THEN
                toSq = overSq + delta(j)
                IF board(toSq) = 0 THEN
                    found = 1
                    taken = board(overSq)
                    board(overSq) = 0
                    jumpPath(depth + 1) = toSq
                    IF jumpMan <> 0 AND (toSq >= 37 OR toSq <= 8) THEN
                        ' a man on the far row: the move ends there
                        AddJump depth + 1
                    ELSE
                        JumpFrom toSq, depth + 1
                    END IF
                    board(overSq) = taken
                END IF
            END IF
        NEXT
    END IF
    IF found = 0 AND depth > 0 THEN AddJump depth
END SUB

SUB MakeMove (ply, index)
    ' Plays a move of the list on the board, for the search, and keeps
    ' what UnmakeMove needs.
    fromSq = mvFrom(ply, index)
    jumps = mvJumps(ply, index)
    piece = board(fromSq)
    undoPiece(ply) = piece
    undoScore(ply) = posScore
    board(fromSq) = 0
    score = posScore - pieceValue(piece, fromSq)
    IF jumps = 0 THEN
        toSq = mvStep(ply, index, 1)
    ELSE
        toSq = fromSq
        FOR i = 1 TO jumps
            nextSq = mvStep(ply, index, i)
            overSq = (toSq + nextSq) \ 2
            taken = board(overSq)
            undoTaken(ply, i) = taken
            board(overSq) = 0
            score = score - pieceValue(taken, overSq)
            toSq = nextSq
        NEXT
        pieceCount = pieceCount - jumps
    END IF
    IF piece = BLACKMAN THEN
        IF toSq >= 37 THEN piece = BLACKKING
    ELSEIF piece = REDMAN THEN
        IF toSq <= 8 THEN piece = REDKING
    END IF
    board(toSq) = piece
    undoTo(ply) = toSq
    posScore = score + pieceValue(piece, toSq)
END SUB

SUB MakeSound (kind)
    IF soundOn = 0 THEN EXIT SUB
    SELECT CASE kind
    CASE 1                                      ' a move
        SOUND 660, .6
    CASE 2                                      ' a jump
        SOUND 220, 1.2
    CASE 3                                      ' a new king
        PLAY "T200 O3 L16 C E G > C"
    CASE 4                                      ' the player wins
        PLAY "T160 O3 L8 C E G > C < G > C2"
    CASE 5                                      ' the computer wins
        PLAY "T120 O2 L4 G E- C2"
    CASE 6                                      ' not a move
        SOUND 150, 1
    END SELECT
END SUB

SUB Mouse (ax, bx, cx, dx)
    ' One call of the mouse driver: ax is the function, and the four
    ' registers come back in the four arguments.
    DEF SEG = VARSEG(mouseCode(0))
    CALL ABSOLUTE(ax, bx, cx, dx, VARPTR(mouseCode(0)))
    DEF SEG
END SUB

SUB MoveCursor (rowStep, colStep)
    row = curRow + rowStep
    col = curCol + colStep
    IF row >= 0 AND row <= 7 AND col >= 0 AND col <= 7 THEN MoveCursorTo row, col
END SUB

SUB MoveCursorTo (row, col)
    oldRow = curRow
    oldCol = curCol
    curRow = row
    curCol = col
    DrawEdge oldRow, oldCol
    DrawEdge curRow, curCol
END SUB

SUB NewBoard
    ' The pieces as a game starts: twelve men a side.
    FOR i = 0 TO 45
        board(i) = OFFBOARD
        marks(i) = 0
    NEXT
    FOR i = 1 TO 32
        sq = sqList(i)
        IF sqRow(sq) <= 2 THEN
            board(sq) = BLACKMAN
        ELSEIF sqRow(sq) >= 5 THEN
            board(sq) = REDMAN
        ELSE
            board(sq) = 0
        END IF
    NEXT
END SUB

SUB NextStop (direction)
    ' Tab: the cursor goes to the next piece that can move or, with a
    ' piece selected, to the next square the piece can go to.
    place = curRow * 8 + curCol
    FOR i = 1 TO 64
        place = (place + direction + 64) MOD 64
        sq = viewSq(place \ 8, place MOD 8)
        IF sq <> 0 THEN
            IF selSq <> 0 THEN
                fits = marks(sq) AND MARKTARGET
            ELSE
                fits = CanStart(sq)
            END IF
            IF fits THEN
                MoveCursorTo place \ 8, place MOD 8
                EXIT FOR
            END IF
        END IF
    NEXT
END SUB

FUNCTION PanelKey
    ' The key a click on the panel stands for: each line that names a
    ' key is a button.  0 when the click was somewhere else.
    PanelKey = 0
    textCol = clickX \ 8 + 1
    IF textCol < panelCol OR textCol >= panelCol + PANELWIDTH THEN EXIT FUNCTION
    SELECT CASE clickY \ charH + 1
    CASE 14
        PanelKey = 13
    CASE 15
        PanelKey = 9
    CASE 16
        PanelKey = 72
    CASE 17
        PanelKey = 85
    CASE 18
        PanelKey = 83
    CASE 19
        PanelKey = 78
    CASE 20
        PanelKey = KEYQUIT
    END SELECT
END FUNCTION

SUB PanelLine (row, attr, text$)
    ' A line of the panel at the right of the board.
    LOCATE row, panelCol
    COLOR attr
    PRINT LEFT$(text$ + SPACE$(PANELWIDTH), PANELWIDTH);
END SUB

SUB Pause (seconds!)
    began! = TIMER
    DO
        passed! = TIMER - began!
        IF passed! < 0 THEN passed! = passed! + 86400
    LOOP WHILE passed! < seconds!
END SUB

SUB PickOrPlace
    ' Enter, or a click: the piece under the cursor is picked, or the
    ' selected piece goes to the square under the cursor.
    sq = viewSq(curRow, curCol)
    isTarget = 0
    IF sq <> 0 AND selSq <> 0 THEN isTarget = marks(sq) AND MARKTARGET
    IF isTarget THEN
        TakeStep sq
    ELSEIF selSq <> 0 AND sq = selSq AND playStep = 0 THEN
        DropSelection
    ELSEIF playStep > 0 THEN
        Feedback "Pick a marked square."
        MakeSound 6
    ELSEIF sq <> 0 AND (board(sq) AND human) <> 0 THEN
        IF CanStart(sq) THEN
            SelectPiece sq
        ELSEIF mvJumps(0, 1) > 0 THEN
            Feedback "That piece cannot jump."
            MakeSound 6
        ELSE
            Feedback "That piece is blocked."
            MakeSound 6
        END IF
    ELSEIF selSq <> 0 THEN
        Feedback "Pick a marked square."
        MakeSound 6
    ELSE
        Feedback "Pick a " + LCASE$(RTRIM$(sideName$(human))) + " piece."
        MakeSound 6
    END IF
END SUB

SUB PlayerTurn
    ' The player's move, made with the cursor.  gameAction is set when
    ' the player asks for a new game (1) or quits (2).
    PushHistory
    DO
        again = 0
        GenMoves human, 0
        FOR i = 1 TO mvCount(0)
            cand(i) = 1
        NEXT
        selSq = 0
        playStep = 0
        playDone = 0
        ShowState "Your move."
        IF mvJumps(0, 1) > 0 THEN standing$ = "You must jump." ELSE standing$ = ""
        ShowNote standing$
        noteDirty = 0
        cursorOn = 1
        DrawEdge curRow, curCol
        FlushKeys
        DO
            keyCode = GetKey
            IF noteDirty THEN
                ShowNote standing$
                noteDirty = 0
            END IF
            IF keyCode = KEYCLICK THEN
                panelCode = PanelKey
                IF panelCode <> 0 THEN keyCode = panelCode
            END IF
            SELECT CASE keyCode
            CASE KEYUP
                MoveCursor -1, 0
            CASE KEYDOWN
                MoveCursor 1, 0
            CASE KEYLEFT
                MoveCursor 0, -1
            CASE KEYRIGHT
                MoveCursor 0, 1
            CASE KEYHOME
                MoveCursor -1, -1
            CASE KEYPGUP
                MoveCursor -1, 1
            CASE KEYEND
                MoveCursor 1, -1
            CASE KEYPGDN
                MoveCursor 1, 1
            CASE 9
                NextStop 1
            CASE KEYBACKTAB
                NextStop -1
            CASE 13, 32
                PickOrPlace
            CASE KEYCLICK
                ' a click on a square of the board
                clickCol = clickX - boardX
                clickRow = clickY - boardY
                IF clickCol >= 0 AND clickCol < 8 * cellW AND clickRow >= 0 AND clickRow < 8 * cellH THEN
                    MoveCursorTo clickRow \ cellH, clickCol \ cellW
                    PickOrPlace
                END IF
            CASE KEYRCLICK
                IF selSq <> 0 AND playStep = 0 THEN DropSelection
            CASE 27
                IF selSq <> 0 AND playStep = 0 THEN
                    DropSelection
                ELSEIF Confirm("Quit?") THEN
                    gameAction = 2
                END IF
            CASE KEYQUIT
                IF Confirm("Quit?") THEN gameAction = 2
            CASE 78                             ' N
                IF Confirm("New game?") THEN gameAction = 1
            CASE 72                             ' H
                IF playStep > 0 THEN
                    Feedback "Pick a marked square."
                ELSE
                    DropSelection
                    ShowState "Thinking..."
                    pick = ChooseMove(human)
                    ShowState "Your move."
                    SelectPiece mvFrom(0, pick)
                    toSq = mvStep(0, pick, 1)
                    MoveCursorTo viewRow(toSq), viewCol(toSq)
                    Feedback "Hint: press Enter."
                END IF
            CASE 85                             ' U
                IF playStep = 0 AND histCount < 2 THEN
                    Feedback "Nothing to undo."
                ELSE
                    ' a jump half made is taken back; or else the
                    ' player's last move and the computer's answer
                    IF playStep = 0 THEN histCount = histCount - 1
                    RestoreHistory
                    selSq = 0
                    DrawBoard
                    ShowCounts
                    again = 1
                END IF
            CASE 83                             ' S
                soundOn = 1 - soundOn
                ShowKeys
            END SELECT
        LOOP UNTIL playDone <> 0 OR again <> 0 OR gameAction <> 0
    LOOP WHILE again
    cursorOn = 0
    DrawEdge curRow, curCol
END SUB

SUB PlayGame
    ' One game, from the first move to the last.
    computer = 3 - human
    NewBoard
    SetView
    histCount = 0
    quietPlies = 0
    pliesPlayed = 0
    gameAction = 0
    selSq = 0
    cursorOn = 0
    standing$ = ""
    ' the cursor starts on a piece of the player's front row
    curRow = 5
    curCol = 2
    IF viewSq(curRow, curCol) = 0 THEN curCol = 3
    DrawScreen
    turn = BLACKBIT
    DO
        GenMoves turn, 0
        IF mvCount(0) = 0 THEN
            winner = 3 - turn
            EXIT DO
        END IF
        IF quietPlies >= DRAWPLIES THEN
            winner = 0
            EXIT DO
        END IF
        IF turn = human THEN
            PlayerTurn
            IF gameAction <> 0 THEN EXIT SUB
        ELSE
            ComputerTurn
        END IF
        turn = 3 - turn
    LOOP
    standing$ = ""
    IF winner = human THEN
        ShowState "You win!"
        MakeSound 4
    ELSEIF winner = computer THEN
        ShowState "The computer wins."
        MakeSound 5
    ELSE
        ShowState "Draw: 40-move rule."
    END IF
    IF NOT Confirm("Play again?") THEN gameAction = 2
END SUB

SUB PushHistory
    ' The position before the player's move, for Undo.  When the list
    ' is full the oldest position goes.
    IF histCount = MAXHISTORY THEN
        FOR i = 1 TO MAXHISTORY - 1
            FOR j = 1 TO 32
                histBoard(i, j) = histBoard(i + 1, j)
            NEXT
            histQuiet(i) = histQuiet(i + 1)
        NEXT
        histCount = MAXHISTORY - 1
    END IF
    histCount = histCount + 1
    FOR j = 1 TO 32
        histBoard(histCount, j) = board(sqList(j))
    NEXT
    histQuiet(histCount) = quietPlies
END SUB

SUB RestoreHistory
    ' The board goes back to the newest position of the list.
    FOR j = 1 TO 32
        board(sqList(j)) = histBoard(histCount, j)
        marks(sqList(j)) = 0
    NEXT
    quietPlies = histQuiet(histCount)
END SUB

FUNCTION Search (side, depth, alpha, beta, ply)
    ' The best score a side can reach from the position on the board,
    ' looking "depth" plies ahead: negamax with alpha-beta cutoffs.  A
    ' position where a jump waits is never scored; the jumps are played
    ' out first.
    nodeCount& = nodeCount& + 1
    checkIn = checkIn - 1
    IF checkIn <= 0 THEN
        checkIn = 8
        IF Elapsed! > timeLimit! THEN abortSearch = 1
    END IF
    IF ply >= MAXPLY THEN
        Search = Evaluate(side)
        EXIT FUNCTION
    END IF
    IF depth <= 0 THEN
        IF NOT HasJump(side) THEN
            Search = Evaluate(side)
            EXIT FUNCTION
        END IF
    END IF
    GenMoves side, ply
    total = mvCount(ply)
    IF total = 0 THEN
        ' no move: the game is lost, and sooner is worse
        Search = ply - WINSCORE
        EXIT FUNCTION
    END IF
    jumps = mvJumps(ply, 1)
    nextDepth = depth - 1
    IF jumps > 0 THEN
        ' a jump with no choice costs no depth
        IF total = 1 THEN nextDepth = depth
    ELSE
        ' the move that cut this ply short last time is tried first
        FOR i = 2 TO total
            IF mvFrom(ply, i) = killFrom(ply) THEN
                IF mvStep(ply, i, 1) = killTo(ply) THEN
                    SWAP mvFrom(ply, i), mvFrom(ply, 1)
                    SWAP mvStep(ply, i, 1), mvStep(ply, 1, 1)
                    EXIT FOR
                END IF
            END IF
        NEXT
    END IF
    opp = 3 - side
    best = -INFINITY
    low = alpha
    FOR i = 1 TO total
        MakeMove ply, i
        IF nextDepth > 0 THEN
            score = -Search(opp, nextDepth, -beta, -low, ply + 1)
        ELSEIF HasJump(opp) THEN
            score = -Search(opp, nextDepth, -beta, -low, ply + 1)
        ELSE
            ' the end of the line: the position is scored as it stands
            nodeCount& = nodeCount& + 1
            score = Evaluate(side)
        END IF
        UnmakeMove ply, i
        IF abortSearch THEN EXIT FOR
        IF score > best THEN
            best = score
            IF score > low THEN
                low = score
                IF low >= beta THEN
                    IF jumps = 0 THEN
                        killFrom(ply) = mvFrom(ply, i)
                        killTo(ply) = mvStep(ply, i, 1)
                    END IF
                    EXIT FOR
                END IF
            END IF
        END IF
    NEXT
    Search = best
END FUNCTION

SUB SelectPiece (sq)
    ' A piece of the player is picked up: the squares the piece can go
    ' to are marked.
    IF selSq <> 0 THEN DropSelection
    FOR i = 1 TO mvCount(0)
        cand(i) = (mvFrom(0, i) = sq)
    NEXT
    selSq = sq
    playStep = 0
    SetTargets
    DrawEdge viewRow(sq), viewCol(sq)
END SUB

SUB SetColor (attr, red, green, blue)
    ' Mixes a color from red, green and blue, each 0 to 63.  EGA has
    ' four shades of each.
    IF screenMode = 12 THEN
        PALETTE attr, 65536 * blue + 256& * green + red
    ELSE
        redPart = (red + 10) \ 21
        greenPart = (green + 10) \ 21
        bluePart = (blue + 10) \ 21
        mix = (redPart \ 2) * 4 + (redPart AND 1) * 32
        mix = mix + (greenPart \ 2) * 2 + (greenPart AND 1) * 16
        mix = mix + (bluePart \ 2) + (bluePart AND 1) * 8
        PALETTE attr, mix
    END IF
END SUB

SUB SetTargets
    ' Marks the next square of every move still open to the selected
    ' piece.
    FOR i = 1 TO mvCount(0)
        IF cand(i) THEN
            toSq = mvStep(0, i, playStep + 1)
            IF (marks(toSq) AND MARKTARGET) = 0 THEN
                marks(toSq) = marks(toSq) OR MARKTARGET
                DrawSquare toSq
            END IF
        END IF
    NEXT
END SUB

SUB SetView
    ' Turns the board so that the player's pieces start at the bottom.
    FOR row = 0 TO 7
        FOR col = 0 TO 7
            IF human = BLACKBIT THEN
                sq = sqAt(7 - row, col)
            ELSE
                sq = sqAt(row, 7 - col)
            END IF
            viewSq(row, col) = sq
            IF sq <> 0 THEN
                viewRow(sq) = row
                viewCol(sq) = col
            END IF
        NEXT
    NEXT
END SUB

SUB ShowChoice (row, label$, value$, active, remark$)
    ' A line of the opening screen.
    LOCATE row, 22
    IF active THEN
        COLOR CBRIGHT
        PRINT CHR$(16); " ";
    ELSE
        COLOR CTEXT
        PRINT "  ";
    END IF
    PRINT LEFT$(label$ + SPACE$(10), 10);
    IF active THEN COLOR CGOLD
    PRINT CHR$(17); " "; value$; " "; CHR$(16);
    COLOR CTEXT
    PRINT "  "; LEFT$(remark$ + SPACE$(26), 26);
END SUB

SUB ShowCounts
    ' How many pieces each side has left.
    blacks = 0
    reds = 0
    FOR i = 1 TO 32
        piece = board(sqList(i))
        IF piece AND BLACKBIT THEN
            blacks = blacks + 1
        ELSEIF piece AND REDBIT THEN
            reds = reds + 1
        END IF
    NEXT
    IF human = BLACKBIT THEN
        blackWho$ = "You"
        redWho$ = "Computer"
    ELSE
        blackWho$ = "Computer"
        redWho$ = "You"
    END IF
    PanelLine 4, CBRIGHT, "Black   " + RIGHT$(STR$(blacks), 2) + "  " + blackWho$
    PanelLine 5, CREDLITE, "Red     " + RIGHT$(STR$(reds), 2) + "  " + redWho$
END SUB

SUB ShowKeys
    PanelLine 13, CTEXT, "Arrows  Move the cursor"
    PanelLine 14, CTEXT, "Enter   Pick or place"
    PanelLine 15, CTEXT, "Tab     Next choice"
    PanelLine 16, CTEXT, "H       Hint"
    PanelLine 17, CTEXT, "U       Undo"
    IF soundOn THEN
        PanelLine 18, CTEXT, "S       Sound is on"
    ELSE
        PanelLine 18, CTEXT, "S       Sound is off"
    END IF
    PanelLine 19, CTEXT, "N       New game"
    PanelLine 20, CTEXT, "Esc     Quit"
    IF mouseOn THEN PanelLine 21, CTEXT, "Click   Pick or place"
END SUB

SUB ShowNote (text$)
    PanelLine 10, CGOLD, text$
END SUB

SUB ShowState (text$)
    PanelLine 9, CBRIGHT, text$
END SUB

SUB StepPiece (fromSq, toSq)
    ' A piece goes one step of its move, on the board and on the screen.
    ' A piece jumped over comes off.
    piece = board(fromSq)
    board(fromSq) = 0
    board(toSq) = piece
    DrawSquare fromSq
    IF ABS(toSq - fromSq) > 5 THEN
        overSq = (fromSq + toSq) \ 2
        board(overSq) = 0
        DrawSquare overSq
        DrawSquare toSq
        ShowCounts
        MakeSound 2
    ELSE
        DrawSquare toSq
        MakeSound 1
    END IF
END SUB

SUB TakeStep (sq)
    ' The player's selected piece goes to a marked square.  When only
    ' one way on is left in a jump, the rest of the jump is played too.
    matches = 0
    FOR i = 1 TO mvCount(0)
        IF cand(i) THEN
            IF mvStep(0, i, playStep + 1) = sq THEN
                matches = matches + 1
                pick = i
            ELSE
                cand(i) = 0
            END IF
        END IF
    NEXT
    fromSq = selSq
    IF playStep = 0 THEN playMan = ((board(fromSq) AND KINGBIT) = 0)
    selSq = 0
    ClearTargets
    StepPiece fromSq, sq
    playStep = playStep + 1
    here = sq
    jumps = mvJumps(0, pick)
    IF jumps > playStep THEN
        IF matches > 1 THEN
            selSq = here
            SetTargets
            DrawEdge viewRow(here), viewCol(here)
            standing$ = "Jump again."
            ShowNote standing$
            EXIT SUB
        END IF
        FOR i = playStep + 1 TO jumps
            Pause .3
            StepPiece here, mvStep(0, pick, i)
            here = mvStep(0, pick, i)
        NEXT
    END IF
    FinishMove here, jumps > 0, playMan
    playDone = 1
END SUB

SUB UnmakeMove (ply, index)
    ' Takes back the move MakeMove played at a ply.
    fromSq = mvFrom(ply, index)
    jumps = mvJumps(ply, index)
    board(undoTo(ply)) = 0
    board(fromSq) = undoPiece(ply)
    IF jumps > 0 THEN
        toSq = fromSq
        FOR i = 1 TO jumps
            nextSq = mvStep(ply, index, i)
            board((toSq + nextSq) \ 2) = undoTaken(ply, i)
            toSq = nextSq
        NEXT
        pieceCount = pieceCount + jumps
    END IF
    posScore = undoScore(ply)
END SUB
