.setcpu "6502"

; Beacon is a self-contained C64GS 8 KiB ROML cartridge. The small vector
; table and CBM80 signature are the normal C64 cartridge autostart format.

GLYPH_SPACE  = 0
GLYPH_PLAYER = 27
GLYPH_BEACON = 28
GLYPH_FLOOR  = 29
GLYPH_TWO    = 30

COLOR_BLACK  = 0
COLOR_WHITE  = 1
COLOR_CYAN   = 3
COLOR_BLUE   = 6
COLOR_YELLOW = 7
COLOR_GREEN  = 13

BOARD_LEFT   = 12
BOARD_TOP    = 6
BOARD_WIDTH  = 16
BOARD_HEIGHT = 8

START_X      = 2
START_Y      = 5
GOAL_X       = 6
GOAL_Y       = 2

.segment "ZEROPAGE"
screen_ptr:  .res 2
color_ptr:   .res 2
text_ptr:    .res 2
text_row:    .res 1
text_col:    .res 1
text_color:  .res 1
text_index:  .res 1
draw_glyph:  .res 1
draw_color:  .res 1
cell_x:      .res 1
cell_y:      .res 1
cell_glyph:  .res 1
cell_color:  .res 1
player_x:    .res 1
player_y:    .res 1
input_now:   .res 1
input_last:  .res 1
input_edge:  .res 1
game_state:  .res 1

.macro DRAW_TEXT source, row, column, color
    lda #<source
    sta text_ptr
    lda #>source
    sta text_ptr+1
    lda #row
    sta text_row
    lda #column
    sta text_col
    lda #color
    sta text_color
    jsr DrawText
.endmacro

.macro DRAW_SCREEN_GLYPH glyph, row, column, color
    lda #<($0400 + (row * 40))
    sta screen_ptr
    lda #>($0400 + (row * 40))
    sta screen_ptr+1
    lda #<($D800 + (row * 40))
    sta color_ptr
    lda #>($D800 + (row * 40))
    sta color_ptr+1
    ldy #column
    lda #glyph
    sta (screen_ptr),y
    lda #color
    sta (color_ptr),y
.endmacro

.segment "CODE"

    .word cart_cold_entry
    .word cart_warm_entry
    .byte $C3, $C2, $CD, $38, $30 ; "CBM80" autostart signature

cart_cold_entry:
    jmp Start

cart_warm_entry:
    jmp Start

Start:
    sei
    cld
    ldx #$FF
    txs

    lda #$00
    sta game_state
    sta input_now
    sta input_last
    sta input_edge

    ; Select VIC bank 0, screen RAM at $0400 and the authored character set
    ; at $2000. CIA port A is input for the port 2 joystick pins.
    lda $DD02
    ora #$03
    sta $DD02
    lda $DD00
    ora #$03
    sta $DD00
    lda #$00
    sta $DC02

    lda #$00
    sta $D020
    sta $D021
    lda #$1B
    sta $D011
    lda #$08
    sta $D016
    lda #$18
    sta $D018
    sta $D418
    sta $D404

    jsr CopyFont
    jsr DrawTitle

MainLoop:
    ; CIA1 PRA ($DC00) has active-low port 2 bits: up, down, left, right,
    ; fire. Convert to active-high and accept only newly pressed bits so a
    ; held direction cannot repeat; release makes the next press effective.
    lda $DC00
    eor #$FF
    and #$1F
    sta input_now
    lda input_last
    eor #$FF
    and input_now
    sta input_edge

    lda game_state
    bne @playing
    lda input_edge
    and #$10
    beq @remember_input
    jsr StartGame
    jmp @remember_input

@playing:
    lda game_state
    cmp #$02
    beq @remember_input
    lda input_edge
    and #$01
    bne @move_up
    lda input_edge
    and #$02
    bne @move_down
    lda input_edge
    and #$04
    bne @move_left
    lda input_edge
    and #$08
    bne @move_right
    jmp @remember_input

@move_up:
    jsr MoveUp
    jmp @remember_input
@move_down:
    jsr MoveDown
    jmp @remember_input
@move_left:
    jsr MoveLeft
    jmp @remember_input
@move_right:
    jsr MoveRight

@remember_input:
    lda input_now
    sta input_last
    jmp MainLoop

CopyFont:
    ldx #$00
@copy:
    lda FontData,x
    sta $2000,x
    inx
    bne @copy
    rts

ClearScreen:
    ldx #$00
@row:
    txa
    asl
    tay
    lda ScreenRows,y
    sta screen_ptr
    iny
    lda ScreenRows,y
    sta screen_ptr+1
    txa
    asl
    tay
    lda ColorRows,y
    sta color_ptr
    iny
    lda ColorRows,y
    sta color_ptr+1
    ldy #$00
@cell:
    lda #GLYPH_SPACE
    sta (screen_ptr),y
    lda #COLOR_BLACK
    sta (color_ptr),y
    iny
    cpy #40
    bne @cell
    inx
    cpx #25
    bne @row
    rts

DrawText:
    lda text_row
    asl
    tay
    lda ScreenRows,y
    sta screen_ptr
    iny
    lda ScreenRows,y
    sta screen_ptr+1
    lda text_row
    asl
    tay
    lda ColorRows,y
    sta color_ptr
    iny
    lda ColorRows,y
    sta color_ptr+1
    lda #$00
    sta text_index
@next:
    ldy text_index
    lda (text_ptr),y
    beq @done
    cmp #$20
    beq @space
    cmp #$32
    beq @two
    sec
    sbc #$40
    jmp @mapped
@space:
    lda #GLYPH_SPACE
    jmp @mapped
@two:
    lda #GLYPH_TWO
@mapped:
    sta draw_glyph
    ldy text_col
    lda draw_glyph
    sta (screen_ptr),y
    lda text_color
    sta (color_ptr),y
    inc text_index
    inc text_col
    jmp @next
@done:
    rts

DrawTitle:
    jsr ClearScreen
    DRAW_TEXT TitleName, 2, 17, COLOR_YELLOW
    DRAW_TEXT TitlePrompt, 5, 13, COLOR_WHITE
    DRAW_TEXT TitleFirstLine, 8, 13, COLOR_CYAN
    DRAW_TEXT TitleSecondLine, 10, 12, COLOR_CYAN
    DRAW_SCREEN_GLYPH GLYPH_PLAYER, 14, 15, COLOR_WHITE
    DRAW_SCREEN_GLYPH GLYPH_BEACON, 14, 24, COLOR_YELLOW
    DRAW_TEXT TitleControls, 18, 10, COLOR_GREEN
    DRAW_TEXT TitlePort, 21, 17, COLOR_CYAN
    rts

StartGame:
    lda #$01
    sta game_state
    lda #START_X
    sta player_x
    lda #START_Y
    sta player_y
    jsr ClearScreen
    DRAW_TEXT TitleName, 2, 17, COLOR_YELLOW
    DRAW_TEXT GameHeading, 4, 12, COLOR_CYAN
    jsr DrawBoard
    DRAW_TEXT GameControls, 16, 10, COLOR_GREEN
    DRAW_TEXT GamePort, 19, 15, COLOR_CYAN
    lda #GOAL_X
    sta cell_x
    lda #GOAL_Y
    sta cell_y
    lda #GLYPH_BEACON
    sta cell_glyph
    lda #COLOR_YELLOW
    sta cell_color
    jsr PutBoardCell
    jsr DrawPlayer
    rts

DrawBoard:
    ldx #$00
@row:
    txa
    clc
    adc #BOARD_TOP
    asl
    tay
    lda ScreenRows,y
    sta screen_ptr
    iny
    lda ScreenRows,y
    sta screen_ptr+1
    txa
    clc
    adc #BOARD_TOP
    asl
    tay
    lda ColorRows,y
    sta color_ptr
    iny
    lda ColorRows,y
    sta color_ptr+1
    ldy #BOARD_LEFT
@cell:
    lda #GLYPH_FLOOR
    sta (screen_ptr),y
    lda #COLOR_BLUE
    sta (color_ptr),y
    iny
    cpy #(BOARD_LEFT + BOARD_WIDTH)
    bne @cell
    inx
    cpx #BOARD_HEIGHT
    bne @row
    rts

PutBoardCell:
    lda cell_y
    clc
    adc #BOARD_TOP
    asl
    tay
    lda ScreenRows,y
    sta screen_ptr
    iny
    lda ScreenRows,y
    sta screen_ptr+1
    lda cell_y
    clc
    adc #BOARD_TOP
    asl
    tay
    lda ColorRows,y
    sta color_ptr
    iny
    lda ColorRows,y
    sta color_ptr+1
    lda cell_x
    clc
    adc #BOARD_LEFT
    tay
    lda cell_glyph
    sta (screen_ptr),y
    lda cell_color
    sta (color_ptr),y
    rts

DrawPlayer:
    lda player_x
    sta cell_x
    lda player_y
    sta cell_y
    lda #GLYPH_PLAYER
    sta cell_glyph
    lda #COLOR_WHITE
    sta cell_color
    jmp PutBoardCell

ErasePlayer:
    lda player_x
    sta cell_x
    lda player_y
    sta cell_y
    lda #GLYPH_FLOOR
    sta cell_glyph
    lda #COLOR_BLUE
    sta cell_color
    jmp PutBoardCell

MoveUp:
    lda player_y
    beq @done
    jsr ErasePlayer
    dec player_y
    jsr DrawPlayer
    jsr CheckGoal
@done:
    rts

MoveDown:
    lda player_y
    cmp #(BOARD_HEIGHT - 1)
    beq @done
    jsr ErasePlayer
    inc player_y
    jsr DrawPlayer
    jsr CheckGoal
@done:
    rts

MoveLeft:
    lda player_x
    beq @done
    jsr ErasePlayer
    dec player_x
    jsr DrawPlayer
    jsr CheckGoal
@done:
    rts

MoveRight:
    lda player_x
    cmp #(BOARD_WIDTH - 1)
    beq @done
    jsr ErasePlayer
    inc player_x
    jsr DrawPlayer
    jsr CheckGoal
@done:
    rts

CheckGoal:
    lda player_x
    cmp #GOAL_X
    bne @done
    lda player_y
    cmp #GOAL_Y
    bne @done
    lda #$02
    sta game_state
    DRAW_TEXT ClearLine, 16, 0, COLOR_BLACK
    DRAW_TEXT ClearLine, 19, 0, COLOR_BLACK
    DRAW_TEXT WinHeading, 17, 17, COLOR_YELLOW
    DRAW_TEXT WinSubheading, 19, 15, COLOR_CYAN
    jsr PlayWinCue
@done:
    rts

PlayWinCue:
    lda #$44
    sta $D400
    lda #$1D
    sta $D401
    lda #$00
    sta $D405
    lda #$F0
    sta $D406
    lda #$0F
    sta $D418
    lda #$11
    sta $D404
    ; Keep the gated 440 Hz triangle audible for a short, fixed cycle count.
    ldx #$28
@outer:
    ldy #$FF
@inner:
    dey
    bne @inner
    dex
    bne @outer
    lda #$10
    sta $D404
    lda #$00
    sta $D418
    rts

.segment "RODATA"

ScreenRows:
.repeat 25, Row
    .word $0400 + (Row * 40)
.endrepeat

ColorRows:
.repeat 25, Row
    .word $D800 + (Row * 40)
.endrepeat

TitleName:       .asciiz "BEACON"
TitlePrompt:     .asciiz "FIRE TO START"
TitleFirstLine:  .asciiz "GUIDE THE SPARK"
TitleSecondLine: .asciiz "FIND YOUR BEACON"
TitleControls:   .asciiz "D PAD MOVES ONE CELL"
TitlePort:       .asciiz "PORT 2"
GameHeading:     .asciiz "FIND THE BEACON"
GameControls:    .asciiz "ARROWS MOVE ONE CELL"
GamePort:        .asciiz "PORT 2 D PAD"
WinHeading:      .asciiz "YOU WIN"
WinSubheading:   .asciiz "BEACON LIT"
ClearLine:       .asciiz "                                        "

FontData:
    ; Glyph 0 is blank; glyphs 1-26 are authored uppercase A-Z. The game
    ; copies all 32 glyphs into RAM before selecting the custom VIC charset.
    .byte $00,$00,$00,$00,$00,$00,$00,$00 ; space
    .byte $18,$24,$42,$42,$7E,$42,$42,$00 ; A
    .byte $7C,$42,$42,$7C,$42,$42,$7C,$00 ; B
    .byte $3C,$42,$40,$40,$40,$42,$3C,$00 ; C
    .byte $78,$44,$42,$42,$42,$44,$78,$00 ; D
    .byte $7E,$40,$40,$7C,$40,$40,$7E,$00 ; E
    .byte $7E,$40,$40,$7C,$40,$40,$40,$00 ; F
    .byte $3C,$42,$40,$4E,$42,$42,$3C,$00 ; G
    .byte $42,$42,$42,$7E,$42,$42,$42,$00 ; H
    .byte $3E,$08,$08,$08,$08,$08,$3E,$00 ; I
    .byte $1E,$04,$04,$04,$44,$44,$38,$00 ; J
    .byte $42,$44,$48,$70,$48,$44,$42,$00 ; K
    .byte $40,$40,$40,$40,$40,$40,$7E,$00 ; L
    .byte $42,$66,$5A,$5A,$42,$42,$42,$00 ; M
    .byte $42,$62,$52,$4A,$46,$42,$42,$00 ; N
    .byte $3C,$42,$42,$42,$42,$42,$3C,$00 ; O
    .byte $7C,$42,$42,$7C,$40,$40,$40,$00 ; P
    .byte $3C,$42,$42,$42,$4A,$44,$3A,$00 ; Q
    .byte $7C,$42,$42,$7C,$48,$44,$42,$00 ; R
    .byte $3C,$42,$40,$3C,$02,$42,$3C,$00 ; S
    .byte $7F,$08,$08,$08,$08,$08,$08,$00 ; T
    .byte $42,$42,$42,$42,$42,$42,$3C,$00 ; U
    .byte $42,$42,$42,$42,$42,$24,$18,$00 ; V
    .byte $42,$42,$42,$5A,$5A,$66,$42,$00 ; W
    .byte $42,$42,$24,$18,$24,$42,$42,$00 ; X
    .byte $41,$41,$22,$14,$08,$08,$08,$00 ; Y
    .byte $7E,$02,$04,$18,$20,$40,$7E,$00 ; Z
    ; A bright diamond-shaped player, a beacon flare, and a gridded floor tile.
    .byte $18,$3C,$7E,$7E,$7E,$3C,$18,$00 ; player
    .byte $18,$5A,$3C,$7E,$3C,$5A,$18,$00 ; beacon
    .byte $FF,$81,$99,$81,$81,$99,$81,$FF ; floor
    .byte $3C,$42,$02,$0C,$30,$40,$7E,$00 ; 2
    .byte $18,$18,$7E,$18,$18,$00,$18,$00 ; flare
FontDataEnd:
.assert (FontDataEnd - FontData) = 256, error, "Beacon charset must be 256 bytes"
