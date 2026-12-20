-- Video DAC for board 0.61 and later.
--
-- Each colour channel has six FPGA pins:
--   dac_x(5 downto 1) : 5-bit R-2R ladder (10k/20k), bit 5 is the MSB.
--   dac_x(0)          : single pin through 287k carrying the 3 LSBs as a
--                       9-half-bit pulse pattern per pixel (1..8 ones for
--                       lsbs 0..7, same symbols as ddr_pattern_gen).
-- So an 8-bit input is in(7 downto 3) on the ladder plus in(2 downto 0) as a
-- pattern on dac_x(0).
--
-- Clocking: clk_pattern = 4.5 x clk_pixel, both from the same Si5351 output
-- (pll_vdac / pll_hdmi), so two pixels are exactly 9 clk_pattern cycles =
-- 18 DDR half-bits. A 9-phase counter in the clk_pattern domain is locked
-- to the pixel clock from a toggle that flips every clk_pixel. Pixel A of
-- each pair goes out in half-bits 0..8, pixel B in 9..17, so B starts in
-- the second half of cycle 4.
--
-- All 18 pins (ladder and pattern) are driven from one altddio_out: every
-- pin changes from an IOE DDR register on the same clk_pattern edge (or
-- half edge), so the ladder bits and the pattern bit are as aligned as the
-- board lets them be, and the ladder can switch mid-cycle at the B pixel.
--
-- Crossing: pixel data is registered on clk_pixel and captured on
-- clk_pattern at fixed phases at least ~1.5 clk_pattern cycles away from
-- where it changes (see the PH_* constants). The path sits in an async SDC
-- group; the margin comes from the phase lock, not from STA.

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

library altera_mf;
use altera_mf.altera_mf_components.all;

entity vdac_r2r_pattern is
    port (
        clk_pixel   : in  std_logic;
        clk_pattern : in  std_logic;
        rst_n       : in  std_logic;
        in_r        : in  std_logic_vector(7 downto 0);
        in_g        : in  std_logic_vector(7 downto 0);
        in_b        : in  std_logic_vector(7 downto 0);
        in_blank_n  : in  std_logic;
        -- Test only, quasi-static (synchronised here). What dac_x(0) does:
        --   000 normal: ones left-aligned in the pixel   001 held low
        --   010 normal pattern of 7 - lsbs               011 held high
        --   100 ones centred in the pixel                101 ones spread evenly
        --   others normal
        lsb_mode    : in  std_logic_vector(2 downto 0) := "000";
        dac_r       : out std_logic_vector(5 downto 0);
        dac_g       : out std_logic_vector(5 downto 0);
        dac_b       : out std_logic_vector(5 downto 0)
    );
end entity vdac_r2r_pattern;

architecture rtl of vdac_r2r_pattern is

    -- Phase counter: the toggle edge (pixel A starting) is seen with
    -- ph_reg = PH_EDGE in steady state; the lock forces that.
    -- tog changes at time c. tog_s(0) samples it at the first edge e1 after
    -- c, tog_s(1) at e1+1, tog_s(2) at e1+2; the edge is visible while
    -- ph_reg is being updated at e1+2, so ph_reg = 0 from e1+2 on.
    --   A captured at the edge leaving ph 8: e1+11 = next A change + 2..3.
    --   B captured at the edge leaving ph 3: e1+6  = B change (c+4.5) + 1.5..2.5.
    constant PH_A    : integer := 8;
    constant PH_B    : integer := 3;
    constant PH_EDGE : integer := 8;

    subtype t_lvl is std_logic_vector(2 downto 0);
    -- k+1 ones centred on half-bit 4
    function lvl_to_sym9_centre(l : t_lvl) return std_logic_vector is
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

    -- k+1 ones spread evenly (Bresenham), most energy at high frequency
    function lvl_to_sym9_spread(l : t_lvl) return std_logic_vector is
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

    function lvl_to_sym9(l : t_lvl) return std_logic_vector is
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

    -- clk_pixel domain
    signal pixel_slow_reg : std_logic_vector(23 downto 0) := (others => '0');
    signal tog_reg        : std_logic := '0';

    -- clk_pattern domain
    signal tog_s          : std_logic_vector(2 downto 0) := (others => '0');
    signal ph_reg         : integer range 0 to 8 := 0;
    signal locked_reg     : std_logic := '0';
    signal pix_a_reg      : std_logic_vector(23 downto 0) := (others => '0');
    signal pix_b_reg      : std_logic_vector(23 downto 0) := (others => '0');
    signal mode_sync      : std_logic_vector(5 downto 0) := (others => '0');
    signal mode_reg       : std_logic_vector(2 downto 0) := (others => '0');

    signal out_h_reg      : std_logic_vector(17 downto 0) := (others => '0');
    signal out_l_reg      : std_logic_vector(17 downto 0) := (others => '0');
    signal out_h_next     : std_logic_vector(17 downto 0);
    signal out_l_next     : std_logic_vector(17 downto 0);
    signal ddio_out       : std_logic_vector(17 downto 0);
    signal aclr           : std_logic;

    -- 6 pin values for one colour channel of one pixel, at half-bit j of the
    -- pixel's 9 (j = 0..8).
    function chan_pins(pix : std_logic_vector(7 downto 0);
                       j : integer; mode : std_logic_vector(2 downto 0))
        return std_logic_vector is
        variable lvl : t_lvl;
        variable sym : std_logic_vector(8 downto 0);
        variable p   : std_logic;
    begin
        lvl := pix(2 downto 0);
        if mode = "010" then
            lvl := not lvl;
        end if;
        if mode = "100" then
            sym := lvl_to_sym9_centre(lvl);
        elsif mode = "101" then
            sym := lvl_to_sym9_spread(lvl);
        else
            sym := lvl_to_sym9(lvl);
        end if;
        p := sym(j);
        if mode = "001" then
            p := '0';
        elsif mode = "011" then
            p := '1';
        end if;
        return pix(7 downto 3) & p;
    end function;

    -- all 18 pins: r(5:0) g(5:0) b(5:0)
    function all_pins(pix : std_logic_vector(23 downto 0);
                      j : integer; mode : std_logic_vector(2 downto 0))
        return std_logic_vector is
    begin
        return chan_pins(pix(23 downto 16), j, mode) &
               chan_pins(pix(15 downto 8),  j, mode) &
               chan_pins(pix(7 downto 0),   j, mode);
    end function;

begin

    ---------------------------------------------------------------------------
    -- clk_pixel side: pixel register and pixel toggle
    ---------------------------------------------------------------------------
    process(clk_pixel, rst_n)
    begin
        if rst_n = '0' then
            pixel_slow_reg <= (others => '0');
            tog_reg        <= '0';
        elsif rising_edge(clk_pixel) then
            tog_reg <= not tog_reg;
            if in_blank_n = '1' then
                pixel_slow_reg <= in_r & in_g & in_b;
            else
                pixel_slow_reg <= (others => '0');
            end if;
        end if;
    end process;

    ---------------------------------------------------------------------------
    -- clk_pattern side: phase lock and capture
    ---------------------------------------------------------------------------
    process(clk_pattern, rst_n)
        variable edge_v : boolean;
    begin
        if rst_n = '0' then
            tog_s      <= (others => '0');
            ph_reg     <= 0;
            locked_reg <= '0';
            pix_a_reg  <= (others => '0');
            pix_b_reg  <= (others => '0');
            mode_sync  <= (others => '0');
            mode_reg   <= (others => '0');
        elsif rising_edge(clk_pattern) then
            tog_s     <= tog_s(1 downto 0) & tog_reg;
            mode_sync <= mode_sync(2 downto 0) & lsb_mode;
            mode_reg  <= mode_sync(5 downto 3);

            edge_v := tog_s(1) = '1' and tog_s(2) = '0';   -- tog rose: pixel A

            if ph_reg = 8 then
                ph_reg <= 0;
            else
                ph_reg <= ph_reg + 1;
            end if;

            -- Lock once. Relock only if the edge is off by more than the
            -- +-1 cycle a sample right on a clock edge can give, so that
            -- case does not make the phase hop about.
            if edge_v then
                if locked_reg = '0' or
                   not (ph_reg = PH_EDGE or ph_reg = PH_EDGE - 1 or ph_reg = 0) then
                    ph_reg     <= 0;
                    locked_reg <= '1';
                end if;
            end if;

            if ph_reg = PH_A then
                pix_a_reg <= pixel_slow_reg;
            end if;
            if ph_reg = PH_B then
                pix_b_reg <= pixel_slow_reg;
            end if;
        end if;
    end process;

    ---------------------------------------------------------------------------
    -- Output sequencing. ph_reg = k drives output cycle k: half-bits 2k (h)
    -- and 2k+1 (l) of the 18. pix_a_reg is valid for ph 0..8 (reloaded on
    -- the edge leaving ph 8), pix_b_reg for ph 4..8 (loaded leaving ph 3).
    ---------------------------------------------------------------------------
    process(ph_reg, pix_a_reg, pix_b_reg, mode_reg)
        variable jh, jl : integer;
    begin
        jh := 2 * ph_reg;
        jl := 2 * ph_reg + 1;
        if jh < 9 then
            out_h_next <= all_pins(pix_a_reg, jh, mode_reg);
        else
            out_h_next <= all_pins(pix_b_reg, jh - 9, mode_reg);
        end if;
        if jl < 9 then
            out_l_next <= all_pins(pix_a_reg, jl, mode_reg);
        else
            out_l_next <= all_pins(pix_b_reg, jl - 9, mode_reg);
        end if;
    end process;

    process(clk_pattern, rst_n)
    begin
        if rst_n = '0' then
            out_h_reg <= (others => '0');
            out_l_reg <= (others => '0');
        elsif rising_edge(clk_pattern) then
            out_h_reg <= out_h_next;
            out_l_reg <= out_l_next;
        end if;
    end process;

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
            width                  => 18
        )
        port map (
            datain_h   => out_h_reg,
            datain_l   => out_l_reg,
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
