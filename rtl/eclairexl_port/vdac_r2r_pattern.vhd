-- Video DAC for board 0.61 and later.
--
-- Each colour channel has six FPGA pins:
--   dac_x(5 downto 1) : 5-bit R-2R ladder (10k/20k), bit 5 is the MSB.
--   dac_x(0)          : single pin through 287k carrying the 3 LSBs as a
--                       9-half-bit pulse pattern (1..8 ones for lsbs 0..7,
--                       same symbols as ddr_pattern_gen).
-- So an 8-bit input is in(7 downto 3) on the ladder plus in(2 downto 0) as a
-- pattern on dac_x(0).
--
-- Clocking: clk_pattern = 4.5 * REPEAT x clk_pixel, both from the same
-- Si5351 output (pll_vdac / pll_hdmi). Each pixel gets REPEAT copies of its
-- 9-half-bit symbol, so two pixels are N = 9 * REPEAT clk_pattern cycles =
-- 2N DDR half-bits. REPEAT = 1 for 74.25 MHz pixels (334 MHz pattern
-- clock), 3 for 27 MHz pixels (364.5 MHz), which puts the pattern at
-- 81 MHz and up, well above the THS7316 filter.
--
-- A phase counter in the clk_pattern domain is locked to the pixel clock
-- from a toggle that flips every clk_pixel. The 2 * REPEAT symbols of a
-- pixel pair are loaded at cycles floor(4.5 * s): even s on a whole cycle
-- (bits 8:0 of a 10-bit shift register), odd s half a cycle in (bits 9:1),
-- the same trick as ddr_pattern_gen. The first REPEAT symbols are pixel A,
-- the rest pixel B.
--
-- Every pin, ladder or pattern, goes through the same 10-bit shift register
-- (a ladder pin's "symbol" is its bit nine times) and one 18-bit
-- altddio_out, so all pins change from IOE DDR registers on the same edge
-- or half edge and the ladder switches exactly where the pixel's pattern
-- starts. All the per-cycle controls come from ring registers so the
-- clk_pattern logic is one mux deep.
--
-- Crossing: symbols are worked out and registered on clk_pixel and
-- captured on clk_pattern at fixed phases 1.5..3 clk_pattern cycles after
-- they change. The path sits in an async SDC group; the margin comes from
-- the phase lock, not from STA.

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

library altera_mf;
use altera_mf.altera_mf_components.all;

entity vdac_r2r_pattern is
    generic (
        REPEAT      : integer := 1      -- 1: clk_pattern = 4.5x pixel, 3: 13.5x
    );
    port (
        clk_pixel   : in  std_logic;
        clk_pattern : in  std_logic;
        rst_n       : in  std_logic;
        in_r        : in  std_logic_vector(7 downto 0);
        in_g        : in  std_logic_vector(7 downto 0);
        in_b        : in  std_logic_vector(7 downto 0);
        in_blank_n  : in  std_logic;
        -- Test only, quasi-static (synchronised here). What dac_x(0) does:
        --   000 normal: ones left-aligned in the symbol  001 held low
        --   010 normal pattern of 7 - lsbs               011 held high
        --   100 ones centred in the symbol               101 ones spread evenly
        --   110 normal, ladder 0->1 switches half a bit late
        --   111 normal, ladder 1->0 switches half a bit late
        lsb_mode    : in  std_logic_vector(2 downto 0) := "000";
        dac_r       : out std_logic_vector(5 downto 0);
        dac_g       : out std_logic_vector(5 downto 0);
        dac_b       : out std_logic_vector(5 downto 0)
    );
end entity vdac_r2r_pattern;

architecture rtl of vdac_r2r_pattern is

    constant N    : integer := 9 * REPEAT;     -- clk_pattern cycles per pixel pair
    constant K_B  : integer := N / 2;          -- first pixel B load (odd symbol)
    constant NPIN : integer := 18;

    -- tog changes at time c. tog_s(0) samples it at the first edge e1 after
    -- c, tog_s(2) at e1+2, which is the edge that sets phase 0. So phase p is
    -- the cycle starting at e1+2+p, and
    --   A captured on the edge leaving phase N-1   = next A change + 2..3
    --   B captured on the edge leaving phase K_B-1 = B change (c+N/2) + 1.5..2.5
    -- A is first loaded in phase 0, B in phase K_B.

    subtype t_lvl  is std_logic_vector(2 downto 0);
    subtype t_sym  is std_logic_vector(8 downto 0);
    type    t_syms is array (0 to NPIN-1) of t_sym;
    type    t_shift is array (0 to NPIN-1) of std_logic_vector(9 downto 0);

    function sym_left(l : t_lvl) return t_sym is
    begin
        case l is
            when "000"  => return "000000010";
            when "001"  => return "000000110";
            when "010"  => return "000001110";
            when "011"  => return "000011110";
            when "100"  => return "000111110";
            when "101"  => return "001111110";
            when "110"  => return "011111110";
            when others => return "111111110";
        end case;
    end function;

    function sym_centre(l : t_lvl) return t_sym is
    begin
        case l is
            when "000"  => return "000010000";
            when "001"  => return "000110000";
            when "010"  => return "000111000";
            when "011"  => return "001111000";
            when "100"  => return "001111100";
            when "101"  => return "011111100";
            when "110"  => return "011111110";
            when others => return "111111110";
        end case;
    end function;

    function sym_spread(l : t_lvl) return t_sym is
    begin
        case l is
            when "000"  => return "100000000";
            when "001"  => return "100010000";
            when "010"  => return "100100100";
            when "011"  => return "101010100";
            when "100"  => return "110101010";
            when "101"  => return "110110110";
            when "110"  => return "111101110";
            when others => return "111111110";
        end case;
    end function;

    function pattern_sym(pix : std_logic_vector(7 downto 0);
                         mode : std_logic_vector(2 downto 0)) return t_sym is
        variable lvl : t_lvl;
    begin
        lvl := pix(2 downto 0);
        case mode is
            when "001"  => return "000000000";
            when "010"  => return sym_left(not lvl);
            when "011"  => return "111111111";
            when "100"  => return sym_centre(lvl);
            when "101"  => return sym_spread(lvl);
            when others => return sym_left(lvl);
        end case;
    end function;

    -- pin order: r(5:0) g(5:0) b(5:0) -> index 17..0
    function pixel_syms(pix : std_logic_vector(23 downto 0);
                        mode : std_logic_vector(2 downto 0)) return t_syms is
        variable s : t_syms;
        variable c : std_logic_vector(7 downto 0);
    begin
        for ch in 0 to 2 loop                       -- 0 = b, 1 = g, 2 = r
            c := pix(8*ch+7 downto 8*ch);
            s(6*ch) := pattern_sym(c, mode);
            for k in 1 to 5 loop
                s(6*ch+k) := (others => c(2+k));    -- ladder bit k = pix bit k+2
            end loop;
        end loop;
        return s;
    end function;

    -- ring constants: bit p set = event in phase p
    function ring_const(kind : integer) return std_logic_vector is
        variable v : std_logic_vector(N-1 downto 0) := (others => '0');
        variable p : integer;
    begin
        for s in 0 to 2*REPEAT-1 loop
            p := (9 * s) / 2;
            if kind = 0 and (s mod 2) = 0 then v(p) := '1'; end if;   -- aligned load
            if kind = 1 and (s mod 2) = 1 then v(p) := '1'; end if;   -- offset load
        end loop;
        if kind = 2 then                                             -- loading B
            for q in K_B to N-1 loop v(q) := '1'; end loop;
        end if;
        if kind = 3 then v(N-1) := '1'; end if;                      -- capture A
        if kind = 4 then v(K_B-1) := '1'; end if;                    -- capture B
        return v;
    end function;

    constant INIT_AL  : std_logic_vector(N-1 downto 0) := ring_const(0);
    constant INIT_OFF : std_logic_vector(N-1 downto 0) := ring_const(1);
    constant INIT_B   : std_logic_vector(N-1 downto 0) := ring_const(2);
    constant INIT_CA  : std_logic_vector(N-1 downto 0) := ring_const(3);
    constant INIT_CB  : std_logic_vector(N-1 downto 0) := ring_const(4);

    -- clk_pixel domain
    signal mode_px_sync : std_logic_vector(5 downto 0) := (others => '0');
    signal syms_slow    : t_syms := (others => (others => '0'));
    signal tog_reg      : std_logic := '0';

    -- clk_pattern domain
    signal tog_s        : std_logic_vector(2 downto 0) := (others => '0');
    signal mode_pt_sync : std_logic_vector(5 downto 0) := (others => '0');
    signal rise_late    : std_logic := '0';
    signal fall_late    : std_logic := '0';
    signal ph_reg       : integer range 0 to N-1 := 0;
    signal locked_reg   : std_logic := '0';
    signal ring_al      : std_logic_vector(N-1 downto 0) := (others => '0');
    signal ring_off     : std_logic_vector(N-1 downto 0) := (others => '0');
    signal ring_b       : std_logic_vector(N-1 downto 0) := (others => '0');
    signal ring_ca      : std_logic_vector(N-1 downto 0) := (others => '0');
    signal ring_cb      : std_logic_vector(N-1 downto 0) := (others => '0');
    signal syms_a       : t_syms := (others => (others => '0'));
    signal syms_b       : t_syms := (others => (others => '0'));
    signal shift_reg    : t_shift := (others => (others => '0'));

    signal ddio_h       : std_logic_vector(NPIN-1 downto 0);
    signal ddio_l       : std_logic_vector(NPIN-1 downto 0);
    signal ddio_out     : std_logic_vector(NPIN-1 downto 0);
    signal aclr         : std_logic;

    -- rotate so that bit 1 moves to bit 0 (next phase's event)
    function rot(v : std_logic_vector(N-1 downto 0)) return std_logic_vector is
    begin
        return v(0) & v(N-1 downto 1);
    end function;

begin

    ---------------------------------------------------------------------------
    -- clk_pixel side: per-pin symbols for this pixel, and the pixel toggle
    ---------------------------------------------------------------------------
    process(clk_pixel, rst_n)
        variable pix : std_logic_vector(23 downto 0);
    begin
        if rst_n = '0' then
            mode_px_sync <= (others => '0');
            syms_slow    <= (others => (others => '0'));
            tog_reg      <= '0';
        elsif rising_edge(clk_pixel) then
            mode_px_sync <= mode_px_sync(2 downto 0) & lsb_mode;
            tog_reg      <= not tog_reg;
            if in_blank_n = '1' then
                pix := in_r & in_g & in_b;
            else
                pix := (others => '0');
            end if;
            syms_slow <= pixel_syms(pix, mode_px_sync(5 downto 3));
        end if;
    end process;

    ---------------------------------------------------------------------------
    -- clk_pattern side: phase lock, capture, shift registers
    ---------------------------------------------------------------------------
    process(clk_pattern, rst_n)
        variable edge_v  : boolean;
        variable relock  : boolean;
        variable sym_v   : t_sym;
        variable old_v   : std_logic;
    begin
        if rst_n = '0' then
            tog_s      <= (others => '0');
            mode_pt_sync <= (others => '0');
            rise_late  <= '0';
            fall_late  <= '0';
            ph_reg     <= 0;
            locked_reg <= '0';
            ring_al    <= (others => '0');
            ring_off   <= (others => '0');
            ring_b     <= (others => '0');
            ring_ca    <= (others => '0');
            ring_cb    <= (others => '0');
            syms_a     <= (others => (others => '0'));
            syms_b     <= (others => (others => '0'));
            shift_reg  <= (others => (others => '0'));
        elsif rising_edge(clk_pattern) then
            tog_s <= tog_s(1 downto 0) & tog_reg;
            mode_pt_sync <= mode_pt_sync(2 downto 0) & lsb_mode;
            if mode_pt_sync(5 downto 3) = "110" then rise_late <= '1'; else rise_late <= '0'; end if;
            if mode_pt_sync(5 downto 3) = "111" then fall_late <= '1'; else fall_late <= '0'; end if;

            -- Lock once. Relock only if the toggle edge is off by more than
            -- the +-1 cycle a sample right on a clock edge can give.
            edge_v := tog_s(1) = '1' and tog_s(2) = '0';
            relock := edge_v and (locked_reg = '0' or
                      not (ph_reg = N-1 or ph_reg = N-2 or ph_reg = 0));

            if relock then
                ph_reg     <= 0;
                locked_reg <= '1';
                ring_al    <= INIT_AL;
                ring_off   <= INIT_OFF;
                ring_b     <= INIT_B;
                ring_ca    <= INIT_CA;
                ring_cb    <= INIT_CB;
            else
                if ph_reg = N-1 then
                    ph_reg <= 0;
                else
                    ph_reg <= ph_reg + 1;
                end if;
                ring_al  <= rot(ring_al);
                ring_off <= rot(ring_off);
                ring_b   <= rot(ring_b);
                ring_ca  <= rot(ring_ca);
                ring_cb  <= rot(ring_cb);
            end if;

            if ring_ca(0) = '1' then
                syms_a <= syms_slow;
            end if;
            if ring_cb(0) = '1' then
                syms_b <= syms_slow;
            end if;

            for i in 0 to NPIN-1 loop
                if ring_b(0) = '1' then
                    sym_v := syms_b(i);
                else
                    sym_v := syms_a(i);
                end if;
                -- Ladder pins only: the first half-bit of a new symbol can
                -- keep the old level on a rising (or falling) edge, i.e. that
                -- edge moves half a bit later. old = last half-bit sent.
                if (i mod 6) /= 0 then
                    if ring_al(0) = '1' then
                        old_v := shift_reg(i)(1);
                    else
                        old_v := shift_reg(i)(2);
                    end if;
                    if rise_late = '1' then
                        sym_v(0) := sym_v(0) and old_v;
                    elsif fall_late = '1' then
                        sym_v(0) := sym_v(0) or old_v;
                    end if;
                end if;
                if ring_al(0) = '1' then
                    shift_reg(i) <= '0' & sym_v;
                elsif ring_off(0) = '1' then
                    shift_reg(i) <= sym_v & shift_reg(i)(2);
                else
                    shift_reg(i) <= "00" & shift_reg(i)(9 downto 2);
                end if;
            end loop;
        end if;
    end process;

    gen_ddio_in : for i in 0 to NPIN-1 generate
        ddio_h(i) <= shift_reg(i)(0);
        ddio_l(i) <= shift_reg(i)(1);
    end generate;

    aclr <= not rst_n;

    -- DDR output registers in the IOEs for all 18 pins.
    u_ddio : altddio_out
        generic map (
            extend_oe_disable      => "OFF",
            intended_device_family => "Cyclone 10 LP",
            invert_output          => "OFF",
            lpm_hint               => "UNUSED",
            lpm_type               => "altddio_out",
            oe_reg                 => "UNREGISTERED",
            power_up_high          => "OFF",
            width                  => NPIN
        )
        port map (
            datain_h   => ddio_h,
            datain_l   => ddio_l,
            outclock   => clk_pattern,
            outclocken => '1',
            oe         => '1',
            aclr       => aclr,
            aset       => '0',
            sclr       => '0',
            sset       => '0',
            dataout    => ddio_out
        );

    dac_r <= ddio_out(17 downto 12);
    dac_g <= ddio_out(11 downto 6);
    dac_b <= ddio_out(5 downto 0);

end architecture rtl;
