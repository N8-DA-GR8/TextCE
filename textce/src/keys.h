typedef enum { INPUT_LOWER, INPUT_UPPER, INPUT_NUM } input_mode_t;
static char key_to_char(uint8_t key, input_mode_t mode) {
    if (mode == INPUT_NUM) {
        switch (key) {
            case sk_0:        return '0';
            case sk_1:        return '1';
            case sk_2:        return '2';
            case sk_3:        return '3';
            case sk_4:        return '4';
            case sk_5:        return '5';
            case sk_6:        return '6';
            case sk_7:        return '7';
            case sk_8:        return '8';
            case sk_9:        return '9';
            case sk_DecPnt:   return '.';
            case sk_Add:      return '+';
            case sk_Sub:      return '-';
            case sk_Mul:      return '*';
            case sk_Div:      return '/';
            case sk_LParen:   return '(';
            case sk_RParen:   return ')';
            case sk_Comma:    return ',';
            case sk_Power:    return '^';
            case sk_Store:    return '=';
            case sk_Chs:      return ' ';
            case sk_Math:     return '_';
            case sk_Apps:     return '?';
            case sk_Prgm:     return '!';
            case sk_GraphVar: return ':';
            default:          return 0;
        }
    }

    char c = 0;
    switch (key) {
        case sk_Math:   c = 'a'; break;
        case sk_Apps:   c = 'b'; break;
        case sk_Prgm:   c = 'c'; break;
        case sk_Recip:  c = 'd'; break;
        case sk_Sin:    c = 'e'; break;
        case sk_Cos:    c = 'f'; break;
        case sk_Tan:    c = 'g'; break;
        case sk_Power:  c = 'h'; break;
        case sk_Square: c = 'i'; break;
        case sk_Comma:  c = 'j'; break;
        case sk_LParen: c = 'k'; break;
        case sk_RParen: c = 'l'; break;
        case sk_Div:    c = 'm'; break;
        case sk_Log:    c = 'n'; break;
        case sk_7:      c = 'o'; break;
        case sk_8:      c = 'p'; break;
        case sk_9:      c = 'q'; break;
        case sk_Mul:    c = 'r'; break;
        case sk_Ln:     c = 's'; break;
        case sk_4:      c = 't'; break;
        case sk_5:      c = 'u'; break;
        case sk_6:      c = 'v'; break;
        case sk_Sub:    c = 'w'; break;
        case sk_Store:  c = 'x'; break;
        case sk_1:      c = 'y'; break;
        case sk_2:      c = 'z'; break;
        case sk_0:      return ' ';
        case sk_DecPnt: return ':';
        case sk_Chs:    return '?';
        case sk_3:      return '!';
        case sk_Add:    return '"';
        default:        return 0;
    }

    if (mode == INPUT_UPPER) {
        c = (char)(c - ('a' - 'A'));
    }
    return c;
}

